"""Show the running firmware and voice settings through the local control app."""
import json
from pathlib import Path
import time
from urllib.error import HTTPError, URLError
from urllib.request import ProxyHandler, build_opener

ROOT = Path(__file__).resolve().parents[1]
client = build_opener(ProxyHandler({}))


def read(path):
    url = 'http://127.0.0.1:8781/api/' + path
    try:
        response = client.open(url, timeout=8)
    except HTTPError as error:
        # A restart invalidates the controller's connection. Only replay
        # this local read once, never an action, denial or invalid reply.
        error.close()
        if error.code not in (502, 503, 504):
            raise
        time.sleep(0.5)
        response = client.open(url, timeout=8)
    with response:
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
    if board['plugins_mask'] & 1:
        mic = read('microphone')
        source = {'pdm_b': 'PORT.B PDM', 'internal': '内蔵'}.get(mic.get('source'), '不明')
        print(f"マイク {source} / 感度 {mic['sensitivity']} / 録音音量 {mic['gain']}")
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
    if read('usage').get('budget_supported'):
        budget = read('budget')
        if 'rust_ok' in budget:
            if not budget['rust_ok']:
                raise SystemExit('本体の Rust 起動テストに失敗しました。')
            print('Rust 起動テスト OK（音声・予算）')
        if 'week_limit' in budget:
            if 'chat_model' in budget:
                print('Abacus 会話', budget['chat_model'])
            if 'stt_model' in budget:
                print('Abacus 文字起こし', budget['stt_model'])
            print(f"Abacus 第{budget['week']}週 {budget['week_used']:,} / {budget['week_limit']:,}、"
                  f"今期 {budget['month_used']:,} / {budget['month_limit']:,} クレジット")
        cost = budget['monthly_usd']
        estimate = '< $0.0001' if 0 < cost < 0.0001 else f'${cost:.4f}'
        print(f"月額概算 {estimate} / ${budget['limit_usd']:.2f}", budget['reason'])


if __name__ == '__main__':
    try:
        main()
    except (URLError, OSError, KeyError, ValueError) as error:
        raise SystemExit(f'本体状態を取得できません。管理アプリと本体の接続を確認してください（{type(error).__name__}）。') from None
