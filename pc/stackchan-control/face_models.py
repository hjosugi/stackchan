"""Install the two official OpenCV models, pinned to their Git LFS digests."""
import hashlib
import os
from pathlib import Path
import shutil
import tempfile
import urllib.request

DIRECTORY = Path(__file__).resolve().parents[2] / '.local/face-models'
REVISION = '48b10fa505aeb51fbd127fc60a5c660040e823b7'
DETECTOR = 'face_detection_yunet/face_detection_yunet_2023mar.onnx'
RECOGNIZER = 'face_recognition_sface/face_recognition_sface_2021dec.onnx'
MODELS = {DETECTOR: '8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4',
          RECOGNIZER: '0ba9fbfa01b5270c96627c4ef784da859931e02f04419c829e83484087c34e79'}


def model_path(key):
    return DIRECTORY / Path(key).name


def verified(path, digest):
    return path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == digest


def install():
    DIRECTORY.mkdir(parents=True, exist_ok=True)
    for key, digest in MODELS.items():
        path = model_path(key)
        if not verified(path, digest):
            with tempfile.NamedTemporaryFile(dir=DIRECTORY, delete=False) as out:
                temporary = Path(out.name)
            try:
                url = f'https://media.githubusercontent.com/media/opencv/opencv_zoo/{REVISION}/models/{key}'
                with urllib.request.urlopen(url, timeout=60) as remote, temporary.open('wb') as out:
                    shutil.copyfileobj(remote, out)
                if not verified(temporary, digest):
                    raise ValueError(f'{path.name}: SHA-256 mismatch')
                os.replace(temporary, path)
            finally:
                temporary.unlink(missing_ok=True)
        print(f'{path.name}: verified')


if __name__ == '__main__':
    install()
