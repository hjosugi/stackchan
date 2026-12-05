"""Local face enrollment and matching for the paired StackChan camera."""
import asyncio
import contextlib
import json
import math
import time
import unicodedata

from aiohttp import ClientError
from bleak.exc import BleakError
from face_models import DETECTOR, MODELS, RECOGNIZER, model_path, verified
from packages import voice


def display_name(value):
    if not isinstance(value, str):
        raise ValueError('呼び名を入力してください。')
    name = unicodedata.normalize('NFC', value).strip()
    if not 1 <= len(name) <= 16 or not all(c.isalnum() or c in ' ・ー_-々' for c in name):
        raise ValueError('呼び名は文字・数字・空白など16文字以内で入力してください。')
    return name


class FaceEncoder:
    def __init__(self):
        import cv2
        import numpy as np
        if not all(verified(model_path(k), sha) for k, sha in MODELS.items()):
            raise ValueError('このPCで python3 pc/stackchan-control/face_models.py を実行してください。')
        self.cv = cv2
        self.np = np
        self.detector = cv2.FaceDetectorYN.create(str(model_path(DETECTOR)), '', (320, 240), 0.85)
        self.recognizer = cv2.FaceRecognizerSF.create(str(model_path(RECOGNIZER)), '')

    def encode(self, jpeg):
        image = self.cv.imdecode(self.np.frombuffer(jpeg, dtype=self.np.uint8), self.cv.IMREAD_COLOR)
        if image is None:
            raise ValueError('カメラ画像を読み取れません。')
        self.detector.setInputSize((image.shape[1], image.shape[0]))
        _, faces = self.detector.detect(image)
        if faces is None or len(faces) != 1:
            return None
        face = faces[0]
        if min(face[2:4]) < 40:
            return None
        crop = self.recognizer.alignCrop(image, face)
        vector = self.recognizer.feature(crop).ravel()
        norm = float(self.np.linalg.norm(vector))
        if not math.isfinite(norm) or norm <= 0:
            return None
        return (vector / norm).tolist()


def match_face(vector, people):
    if vector is None or not people:
        return ''
    scores = sorted(((sum(x*y for x, y in zip(vector, reference, strict=True)), name)
                     for name, reference in people.items()), reverse=True)
    best, name = scores[0]
    if best < 0.50 or (len(scores) > 1 and best - scores[1][0] < 0.08):
        return ''
    return name


class Faces:
    def __init__(self, controller):
        self.controller = controller
        self.path = controller.config_path.parent / 'faces.json'
        self.data = json.loads(self.path.read_text()) if self.path.exists() else {'enabled': False, 'people': {}}
        self.lock = asyncio.Lock()
        self.encoder = None
        self.current = self.previous = ''
        self.seen = 0
        self.error = ''

    def state(self):
        return {'names': list(self.data['people']), 'enabled': self.data['enabled'],
                'current': self.current if time.monotonic() - self.seen < 4 else '', 'error_message': self.error}

    def encode(self, jpeg):
        if self.encoder is None:
            self.encoder = FaceEncoder()
        return self.encoder.encode(jpeg)

    async def publish(self, target, name):
        async with self.controller.lock:
            if self.controller.transport is not target or self.controller.maintenance:
                return False
            await self.controller._send(target, {'op': 'speaker', 'name': name})
            return True

    async def change(self, action, value):
        async with self.lock:
            data = {'enabled': self.data['enabled'], 'people': self.data['people'].copy()}
            if action == 'enroll':
                name = display_name(value)
                if name in data['people'] or len(data['people']) >= 32:
                    raise ValueError('別の呼び名を使うか、以前の登録を削除してください（最大32人）。')
                sample = await asyncio.to_thread(self.encode, await self.controller.frame('camera'))
                if sample is None:
                    raise ValueError('登録する人が一人だけ、大きく正面に映るようにしてください。')
                if match_face(sample, data['people']):
                    raise ValueError('同じ顔はすでに登録されています。')
                if not data['people']:
                    data['enabled'] = True
                data['people'][name] = sample
            elif action == 'delete':
                name = display_name(value)
                if name not in data['people']:
                    raise ValueError('この呼び名は登録されていません。')
                del data['people'][name]
                if not data['people']:
                    data['enabled'] = False
            elif action == 'enable' and type(value) is bool and (not value or data['people']):
                data['enabled'] = value
            else:
                raise ValueError('顔の登録または照合設定を選んでください。')
            voice.write_receipt(self.path, data)
            self.data = data
            was_known = bool(self.current)
            self.current = self.previous = self.error = ''
            if was_known:
                with contextlib.suppress(ValueError, ClientError, OSError, TimeoutError, BleakError, EOFError):
                    await self.publish(self.controller.transport, '')
            return self.state()

    async def watch(self):
        while True:
            await asyncio.sleep(1)
            if not self.data['enabled'] or self.controller.maintenance:
                continue
            async with self.lock:
                if not self.data['enabled']:
                    continue
                target = self.controller.transport
                try:
                    started = time.monotonic()
                    sample = await asyncio.to_thread(self.encode, await self.controller.frame('camera'))
                    name = match_face(sample, self.data['people'])
                    now = time.monotonic()
                    stable = name if name == self.previous and now - self.seen < 4 and now - started < 3 else ''
                    if (stable or self.current) and not await self.publish(target, stable):
                        name = stable = ''
                    self.current, self.previous, self.seen, self.error = stable, name, now, ''
                except (ValueError, ClientError, OSError, RuntimeError, ImportError, TimeoutError, BleakError, EOFError):
                    if self.current:
                        with contextlib.suppress(Exception):
                            await self.publish(target, '')
                    self.current = self.previous = ''
                    self.error = 'カメラまたは顔照合モデルを確認してください。'
