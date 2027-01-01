"""Transport-independent validation of settings and bounded device commands."""
import ipaddress
import math
import re
from datetime import date

DEFAULT_CONFIG = {"transport": "wifi", "wifi_host": "stackchan-voice.local", "ble_address": ""}


def validate_config(data):
    if not isinstance(data, dict) or set(data) - set(DEFAULT_CONFIG):
        raise ValueError("接続設定の形式が不正です。")
    result = DEFAULT_CONFIG | data
    if result["transport"] not in ("wifi", "ble"):
        raise ValueError("通信方法は Wi-Fi または Bluetooth を選んでください。")
    host = result["wifi_host"]
    if not isinstance(host, str):
        raise ValueError("Wi-FiのIPアドレスを入力してください。")
    try:
        address = ipaddress.IPv4Address(host)
        allowed = any(address in ipaddress.ip_network(network) for network in
                      ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "100.64.0.0/10"))
    except ipaddress.AddressValueError:
        allowed = bool(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9-]{0,62}\.local", host))
    if not allowed:
        raise ValueError("Wi-FiにはLANのIPv4アドレス、または .local 名を指定してください。")
    ble = result["ble_address"]
    if not isinstance(ble, str) or (ble and not re.fullmatch(
            r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}|[0-9a-fA-F-]{36}", ble)):
        raise ValueError("Bluetooth機器を検索して選んでください。")
    if result["transport"] == "ble" and not ble:
        raise ValueError("Bluetooth機器を検索して選んでください。")
    return result


MEMORY_CAPACITY = 8192  # AKFW 0.6: fixed slots in the device's memory area
# 本体の scv_sensor_policy.h と同じ順番。
SENSOR_EVENTS = ('head_tap', 'head_stroke', 'head_hold', 'shake', 'hand_over', 'room_dark', 'room_bright')
SENSOR_ACTIONS = ('none', 'listen', 'wake', 'happy', 'surprise', 'sleep', 'speak')


def validate_command(data):
    if not isinstance(data, dict):
        raise ValueError("操作の形式が不正です。")
    op = data.get("op")
    if op not in ("timer", "move", "home", "stop", "heartbeat", "status", "chat", "chat_status", "chat_reset", "mic_settings", "mic_config", "mic_calibrate", "mic_cancel", "screen_settings", "screen_config",
                  'assistant_settings', 'assistant_config', 'hardware', 'usage', 'listening_stats', 'history', 'behavior_settings', 'behavior_config', 'sleep', 'wake', 'autonomy_pause', 'autonomy_resume', 'device_update', 'device_update_ack', 'memory', 'memory_delete', 'memory_organize', 'memory_summary',
                  'memory_config', 'brain', 'sensors', 'sensor_test', 'budget'):
        raise ValueError("未対応の操作です。")
    result = {"op": op}
    if op == 'timer':
        action = data.get('action')
        if action not in ('status', 'start', 'pause', 'resume', 'cancel', 'snooze'):
            raise ValueError('タイマーの操作を選んでください。')
        result['action'] = action
        if action != 'status':
            if type(data.get('revision')) is not int or not 0 <= data['revision'] <= 0xffffffff:
                raise ValueError('タイマーを読み直してください。')
            result['revision'] = data['revision']
        if action == 'start':
            seconds, label = data.get('seconds'), data.get('label')
            if type(seconds) is not int or not 1 <= seconds <= 86400:
                raise ValueError('タイマーは1秒から24時間で指定してください。')
            if not isinstance(label, str) or len(label.encode('utf-8')) > 72 or not all(c.isprintable() or c == '　' for c in label):
                raise ValueError('用件は日本語で24文字以内にしてください。')
            result.update(seconds=seconds, label=label.strip())
        if set(data) != set(result):
            raise ValueError('タイマーの操作に不要な項目が含まれています。')
    if op == 'assistant_config':
        from faces import display_name
        result['name'] = display_name(data.get('name'))
    if op == 'behavior_config':
        if type(data.get('sleep_enabled')) is not bool:
            raise ValueError('スリープのON/OFFを選んでください。')
        result['sleep_enabled'] = data['sleep_enabled']
        for name, allowed in (('sleep_after_s', (30, 60, 180, 300, 600)), ('dim_percent', (5, 10, 20, 30)),
                              ('history_mode', (0, 1, 2)), ('voice_mode', (0, 1, 2, 3)), ('autonomy_mode', (0, 1, 2)),
                              ('autonomy_interval_s', (15, 30, 60, 180, 300))):
            if type(data.get(name)) is not int or data[name] not in allowed:
                raise ValueError('動作設定は画面の選択肢から選んでください。')
            result[name] = data[name]
        # 呼ばれた後の会話（0.7.5 の本体から）。送られないときは本体の今の値を保つ。
        for name, allowed in (('follow_mode', (0, 1, 2)), ('follow_minutes', (1, 3, 5, 10)),
                              ('wake_only', (0, 1)), ('voice_lights', (0, 1))):
            if name not in data:
                continue
            if type(data[name]) is not int or data[name] not in allowed:
                raise ValueError('動作設定は画面の選択肢から選んでください。')
            result[name] = data[name]
        # センサーの動作（0.7.6 の本体から）。SENSOR_EVENTS の順に動作の番号。
        if 'sensor_actions' in data:
            actions = data['sensor_actions']
            if (not isinstance(actions, list) or len(actions) != len(SENSOR_EVENTS)
                    or any(type(action) is not int or not 0 <= action < len(SENSOR_ACTIONS) for action in actions)):
                raise ValueError('センサーの動作は画面の選択肢から選んでください。')
            result['sensor_actions'] = list(actions)
    if op == 'sensor_test':
        if data.get('event') not in SENSOR_EVENTS:
            raise ValueError('試すセンサーを選んでください。')
        result['event'] = data['event']
    if op in ('usage', 'listening_stats'):
        for name in ('from', 'to'):
            value = data.get(name, 0)
            if type(value) is not int or (value and not 20200101 <= value <= 20991231):
                raise ValueError('期間は2020年から2099年の年月日で指定してください。')
            if value:
                try:
                    date(value // 10000, value // 100 % 100, value % 100)
                except ValueError as error:
                    raise ValueError('存在する年月日を選んでください。') from error
            result[name] = value
        if result['from'] and result['to'] and result['from'] > result['to']:
            raise ValueError('開始日は終了日以前にしてください。')
    if op == 'memory':
        if type(data.get('index')) is not int or not 0 <= data['index'] < MEMORY_CAPACITY:
            raise ValueError('記憶の番号が不正です。')
        result['index'] = data['index']
    if op == 'memory_config':
        if data.get('organize_mode') not in (0, 1) or type(data.get('organize_mode')) is not int:
            raise ValueError('記憶の整理のしかたを選んでください。')
        result['organize_mode'] = data['organize_mode']
    if op == 'memory_delete':
        if type(data.get('entry_id')) is not int or not 1 <= data['entry_id'] <= 0xffffffff:
            raise ValueError('削除する記憶を選んでください。')
        result['entry_id'] = data['entry_id']
    if op == 'history':
        if type(data.get('index')) is not int or not 0 <= data['index'] < 4:
            raise ValueError('履歴の番号が不正です。')
        result['index'] = data['index']
    if op == 'device_update_ack':
        if type(data.get('request_id')) is not int or not 1 <= data['request_id'] <= 0xffffffff or type(data.get('state')) is not int or data['state'] not in (2, 3):
            raise ValueError('本体の更新要求が不正です。')
        result |= {'request_id': data['request_id'], 'state': data['state']}
    if op == 'mic_calibrate':
        if set(data) != {'op', 'level_only'} or type(data['level_only']) is not bool:
            raise ValueError('マイクのテスト方法を選んでください。')
        result['level_only'] = data['level_only']
    if op == 'mic_cancel':
        if set(data) != {'op', 'trial_id'} or type(data['trial_id']) is not int or not 1 <= data['trial_id'] <= 0xffffffff:
            raise ValueError('中止するテストを選んでください。')
        result['trial_id'] = data['trial_id']
    if op == 'mic_config':
        if 'source' in data:
            if data['source'] not in ('internal', 'pdm_b'):
                raise ValueError('内蔵マイクか PORT.B の Unit Mini PDM を選んでください。')
            result['source'] = data['source']
        for name, low, high, step in (('gain', 50, 300, 25), ('sensitivity', 1, 5, 1), ('silence_ms', 500, 5000, 250),
                                      ('wait_start_ms', 1000, 10000, 1000), ('max_record_ms', 4000, 20000, 1000)):
            value = data.get(name)
            if type(value) is not int or not low <= value <= high or value % step:
                raise ValueError('マイク設定の値が不正です。画面の範囲内で選んでください。')
            result[name] = value
    if op == 'screen_config':
        for name, allowed in (('font_size', (12, 16, 20, 24)), ('bubble_width', (160, 220, 280)), ('scroll_speed', (20, 38, 60))):
            value = data.get(name)
            if type(value) is not int or value not in allowed:
                raise ValueError('表示設定の値が不正です。画面の選択肢から選んでください。')
            result[name] = value
    if op == "chat":
        value = data.get("text")
        if not isinstance(value, str) or not value.strip() or len(value) > 80 or len(value.encode("utf-8")) > 280:
            raise ValueError("会話は1回80文字以内で入力してください。")
        result["text"] = value.strip()
    if op in ("move", "home"):
        for name, low, high, default in (("yaw", -60, 60, 0), ("pitch", 0, 75, 0), ("speed", 5, 45, 25)):
            value = data.get(name, default if op == "home" or name == "speed" else None)
            if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) or not low <= value <= high:
                raise ValueError(f"{name} は {low}〜{high} の数値です。")
            result[name] = value
    return result
