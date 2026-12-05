"""OpenAI互換の faster-whisper STTサーバ。

StackChanのlocalプロファイルが叩く:
  /v1/audio/transcriptions  … 音声→文字
LANへ公開するため、PCのファイルへ書き込むエンドポイントは持たない。
環境変数:
  STT_MODEL   例 Systran/faster-whisper-small（既定）
  STT_DEVICE  cpu（既定）
  STT_COMPUTE int8（既定・CPU向け）
  STT_PORT    8000（uvicorn起動時に使用）
"""

import json
import os
import tempfile
import threading
from pathlib import Path

from faster_whisper import WhisperModel
from fastapi import FastAPI, File, Form, UploadFile
from fastapi.responses import JSONResponse, PlainTextResponse

_MODEL_NAME = os.environ.get("STT_MODEL", "Systran/faster-whisper-small")
_DEVICE = os.environ.get("STT_DEVICE", "cpu")
_COMPUTE = os.environ.get("STT_COMPUTE", "int8")

_REPO_ROOT = Path(__file__).resolve().parents[2]

app = FastAPI(title="m5-local-stt")
_model: WhisperModel | None = None


def _get_model() -> WhisperModel:
    global _model
    if _model is None:
        model_path = _MODEL_NAME
        receipt = _REPO_ROOT / '.local/packages/local-stt-model.json'
        if _MODEL_NAME == 'Systran/faster-whisper-small' and receipt.is_file():
            saved = json.loads(receipt.read_text())
            snapshot = Path(saved['path']).resolve()
            if snapshot.is_relative_to((_REPO_ROOT / '.local/hf-cache/hub').resolve()) and snapshot.is_dir():
                model_path = str(snapshot)
        _model = WhisperModel(model_path, device=_DEVICE, compute_type=_COMPUTE,
                              download_root=str(_REPO_ROOT / '.local/hf-cache/hub'), local_files_only=True)
    return _model


@app.on_event("startup")
def _warmup() -> None:
    # 端末の初回リクエストが遅くならないよう、起動時に別スレッドでモデルを読み込む。
    threading.Thread(target=_get_model, daemon=True).start()


@app.get("/health")
def health() -> dict:
    return {"ok": True, "model": _MODEL_NAME, "loaded": _model is not None}


# 通常のdefにして、FastAPIのスレッドプールで実行する。async defのまま同期の
# transcribe()を呼ぶと、変換が終わるまで/healthなど他の要求も止まる。
@app.post("/v1/audio/transcriptions")
def transcriptions(
    file: UploadFile = File(...),
    model: str = Form("whisper-1"),
    response_format: str = Form("json"),
):
    audio = file.file.read()
    with tempfile.NamedTemporaryFile(suffix=".wav") as handle:
        handle.write(audio)
        handle.flush()
        segments, _info = _get_model().transcribe(handle.name, language="ja")
        text = "".join(segment.text for segment in segments).strip()
    if response_format == "text":
        return PlainTextResponse(text)
    return JSONResponse({"text": text})
