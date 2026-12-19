"""Show the running firmware and voice settings through the local control app."""
import json
from pathlib import Path
from urllib.error import URLError
from urllib.request import ProxyHandler, build_opener

ROOT = Path(__file__).resolve().parents[1]
client = build_opener(ProxyHandler({}))


def read(path):
    with client.open('http://127.0.0.1:8781/api/' + path, timeout=8) as response:
        return json.load(response)


def main():
    board = read('status')
    print(f"本体 {board['version']} / {board['build_id']} / 機能構成 {board['plugins_mask']}")
    receipt = ROOT / '.local/packages/stackchan-voice.json'
    if receipt.is_file():
        saved = json.loads(receipt.read_text())
        if (board['build_id'], board['version']) != (saved['source_id'], saved['version']):
            raise SystemExit('本体とこのPCの導入記録が一致しません。')
        print('導入記録との照合 OK')
    settings = read('behavior')
    modes = {0: 'オフ', 1: 'タップ', 2: '呼びかけ', 3: 'タップと呼びかけ'}
    print(f"音声入力 {modes[settings['voice_mode']]} / 保存状態 {settings['save_state']}")
    hearing = {
        'trigger': '「ハイ、スタックチャン」の合図待ち（待機中の話し声は送信しません）',
        'no_trigger': '合図を検出できません。待機中の話し声は送信しません。',
        'device': '「ハイ、スタックチャン」は本体で、呼び名は文字起こしで聞き取り中',
        'transcription': '文字起こしで呼び名を聞き取り中（本体のモデルは使っていません。未導入か、RAM 不足で停止中）',
        'idle': '待ち受け休止中',
        'unavailable': 'マイクまたは録音バッファを準備できません。再試行中です。',
    }
    if settings['voice_mode'] >= 2 and board.get('wake_word') in hearing:
        print('呼びかけ', hearing[board['wake_word']])
        if 'wake_hits' in board:
            print(f"起動後の本体検出 {board['wake_hits']} 回 / 処理 {board.get('loop_stage', '不明')}")
    if board.get('voice_agent'):
        print('呼び名', read('assistant')['name'])


if __name__ == '__main__':
    try:
        main()
    except (URLError, OSError, KeyError, ValueError) as error:
        raise SystemExit(f'本体状態を取得できません。管理アプリと本体の接続を確認してください（{type(error).__name__}）。') from None
