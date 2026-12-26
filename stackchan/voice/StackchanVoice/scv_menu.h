#pragma once
#include <atomic>

namespace {
std::atomic<bool> inMenu{false};
int menuPage = 0, menuIndex = 0, usagePeriod = 0, memoryIndex = 0;
uint32_t memoryDeleteId = 0;  // 削除の確認画面を開いたときに表示していた記憶
bool menuResumeAutonomy = false;
uint32_t lastProactiveMs = 0;
void loadSettings() { lastProactiveMs = millis(); }
void resetProactiveTimer() { lastProactiveMs = millis(); }
void autonomyTick();  // defined with the single servo owner in scv_remote.h
constexpr int kMenuCount = 5, kMenuRowsY0 = 30, kMenuRowH = 40;
const char* kVoiceLabels[] = {"OFF", "タップ", "呼びかけ", "タップと呼びかけ"};
const char* kHistoryLabels[] = {"保存しない", "履歴のみ", "履歴と記憶"};
const char* kAutonomyLabels[] = {"OFF", "表情のみ", "表情と首"};
const char* kFollowLabels[] = {"毎回名前で呼ぶ", "応答継続", "絶対応答継続"};
// 会話タブの「呼ばれた後の会話・自律動作へ」から開く。0〜10 と記憶の 11〜13 の次の番号。
constexpr int kFollowPage = 14;
// 自律動作の「センサーの動作へ」から開く。15 に頭の3つ、16 にほかの4つ。
constexpr int kSensorPage = 15, kSensorPage2 = 16, kSensorRows = 4;
constexpr int kMicSourcePage = 17;
bool sensorPage(int page) { return page == kSensorPage || page == kSensorPage2; }
// センサーのページの行に対応する起きたこと。「ほかのセンサーへ」の行と、起きたことのない行は -1。
int sensorPageEvent(int page, int row) {
  if (row < 0 || row >= kSensorRows || (page == kSensorPage && row == 3)) return -1;
  const int event = (page == kSensorPage ? 0 : 3) + row;
  return event < scv_sensor::kEventCount ? event : -1;
}
bool memoryPage(int page) { return page >= 11 && page <= 13; }
int menuTab(int page) {
  if (memoryPage(page)) return 4;
  switch (page) {
    case 0: case 7: case kFollowPage: case kSensorPage: case kSensorPage2: return 0;
    case 1: case 3: case kMicSourcePage: return 1;
    case 2: case 6: return 2;
    default: return 3;  // 情報: 4, 5, 8, 9, 10
  }
}
uint32_t usagePeriodStart(uint32_t today) {
  if (!today) return 0;
  return usagePeriod == 0   ? today
         : usagePeriod == 1 ? today - 6
         : usagePeriod == 2 ? scv_usage::toDay(scv_usage::fromDay(today) / 100 * 100 + 1)
                            : today - 29;
}
String tokenCount(uint64_t value) {
  char text[24];
  snprintf(text, sizeof(text), "%llu", static_cast<unsigned long long>(value));
  return text;
}
void drawMenuPanel() {
  auto& d = M5.Display;
  const auto behavior = behaviorSnapshot();
  String rows[kMenuCount];
  rows[0] = String("会話先: ") + (backendLocal ? "local" : "cloud");
  rows[1] = String("音声: ") +
            (!scv_features::has(scv_features::Microphone) ? "未導入" : kVoiceLabels[behavior.voiceMode]);
  rows[2] = String("履歴: ") + kHistoryLabels[behavior.historyMode];
  rows[3] = "呼ばれた後の会話・自律動作へ";
  rows[4] = "とじる";
  if (menuPage == 1 || menuPage == 3 || menuPage == kMicSourcePage) {
    const auto mic = micSnapshot();
    const char* sensitivities[] = {"ひくい", "ややひくい", "ふつう", "ややたかい", "たかい"};
    rows[0] = String("録音音量: ") + mic.gain + "%";
    rows[1] = String("検出感度: ") + sensitivities[mic.sensitivity - 1];
    rows[2] = "録音時間の設定へ";
    rows[3] = mic.source == scv_mic::Source::PdmB ? "入力: PDM (PORT.B)・設定へ" : "入力: 内蔵マイク・設定へ";
    if (menuPage == kMicSourcePage) {
      rows[0] = mic.source == scv_mic::Source::Internal ? "選択中: 内蔵マイク" : "内蔵マイクを使う";
      rows[1] = mic.source == scv_mic::Source::PdmB ? "選択中: PDM (PORT.B)" : "PDM (PORT.B) を使う";
      rows[2] = "音量・感度・時間を標準に戻す";
      rows[3] = "音量・感度の設定へ";
    }
    if (menuPage == 3) {
      rows[0] = String("無音終了: ") + String(mic.silenceMs / 1000.0f, 2) + "秒";
      rows[1] = String("話し始め: ") + mic.waitStartMs / 1000 + "秒待つ";
      rows[2] = String("話す時間: 最大") + mic.maxRecordMs / 1000 + "秒";
      rows[3] = "音量・感度の設定へ";
    }
    if (!scv_features::has(scv_features::Microphone)) {
      rows[0] = "音声プラグインは未導入";
      rows[1] = "情報 → プラグインで選択";
      rows[2] = "追加後に音声モードを選択";
      rows[3] = "今はマイクOFFです";
    }
    if (micSaveError()) rows[4] = "保存失敗: とじると再試行";
  } else if (menuPage == 2) {
    const auto screen = screenSnapshot();
    rows[0] = String("文字サイズ: ") + screen.fontSize + "px";
    rows[1] = String("吹き出し幅: ") + screen.width + "px";
    rows[2] = String("文字の速さ: ") + (screen.speed == 20   ? "ゆっくり"
                                        : screen.speed == 38 ? "標準"
                                                             : "速い");
    rows[3] = "スリープ設定へ";
    if (screenSaveError()) rows[4] = "保存失敗: とじると再試行";
  } else if (menuPage == 4) {
    const auto h = hardwareSnapshot();
    rows[0] = h.batteryReady
                  ? String("電池: 約") + h.batteryPercent + "% " + (h.currentMa < -20 ? "充電中" : "")
                  : "電池: 確認できません";
    rows[1] = h.sdMounted ? String("SD空き: ") + formatBytes(h.sdTotal - h.sdUsed) : "SD: 未認識";
    rows[2] = "期間別の使用量へ";
    rows[3] = "プラグインの選択・導入へ";
  } else if (menuPage == 10) {
    const auto h = hardwareSnapshot();
    rows[0] = h.sdMounted ? String("SD合計: ") + formatBytes(h.sdTotal) : "SD: 未認識";
    rows[1] = h.sdMounted ? String("SD使用: ") + formatBytes(h.sdUsed) : "SDを確認してください";
    rows[2] = h.sdMounted ? String("SD空き: ") + formatBytes(h.sdTotal - h.sdUsed) : "フォーマットはしません";
    rows[3] = String("バージョン: ") + SCV_FIRMWARE_VERSION;
  } else if (menuPage == 5) {
    uint32_t today = currentUsageDay();
    const auto total = usageFor(usagePeriodStart(today), today);
    const char* periods[] = {"今日", "7日間", "今月", "30日間"};
    rows[0] = String("期間: ") + periods[usagePeriod];
    rows[1] = String("入力: ") + tokenCount(total.input);
    rows[2] = String("キャッシュ: ") + tokenCount(total.cached);
    rows[3] = String("出力: ") + tokenCount(total.output);
    if (!today) rows[1] = "時刻を同期しています";
    if (today && usagePeriodStart(today) < usageStarted) rows[4] = "記録開始後のみ / とじる";
  } else if (menuPage == 6) {
    rows[0] = String("自動スリープ: ") + (behavior.sleepEnabled ? "ON" : "OFF");
    rows[1] = String("待ち時間: ") + behavior.sleepAfter + "秒";
    rows[2] = String("眠るときの明るさ: ") + behavior.dimPercent + "%";
    rows[3] = "今すぐ眠る";
  } else if (menuPage == kFollowPage) {
    if (scv_features::has(scv_features::LiveVoice)) {
      rows[0] = behavior.wakeOnly ? "ハイ、スタックチャン で開始" : String("呼ばれた後: ") + kFollowLabels[behavior.followMode];
      rows[1] = behavior.wakeOnly ? "「どうぞ」の後に1回話す" : String("待つ時間: ") + behavior.followMinutes + "分";
      rows[2] = behavior.wakeOnly ? "音声送信: 合図の後だけ" : "音声送信: 話し声ごと";
    } else {
      rows[0] = "ライブ音声会話は未導入";
      rows[1] = "情報 → プラグインで追加";
      rows[2] = "";
    }
    rows[3] = "自律動作の設定へ";
  } else if (menuPage == 7) {
    rows[0] =
        String("自律: ") +
        (!scv_features::has(scv_features::Autonomy) ? "未導入" : kAutonomyLabels[behavior.autonomyMode]);
    rows[1] = String("間隔: ") + behavior.autonomyInterval + "秒";
    rows[2] = autonomyPaused && !menuResumeAutonomy ? "自律動作を再開する" : "自律動作を一時停止する";
    rows[3] = "センサーの動作へ";
  } else if (sensorPage(menuPage)) {
    // 頭のタッチ・ゆれ・手かざし・明るさ。触るたびに次の動作へ。
    for (int i = 0; i < kSensorRows; ++i) {
      const int event = sensorPageEvent(menuPage, i);
      if (event < 0) continue;
      rows[i] = String(scv_sensor::kEventLabels[event]) + ": " +
                (sensorAvailable(event) ? scv_sensor::kActionLabels[behavior.sensorActions[event]] : "センサーなし");
    }
    if (menuPage == kSensorPage) rows[3] = "ほかのセンサーへ";
  } else if (menuPage == 8) {
    rows[0] = String(pluginIndex + 1) + "/11 " + kPluginNames[pluginIndex];
    rows[1] = String("選択: ") + ((pluginSelection & (1 << pluginIndex)) ? "ON" : "OFF");
    rows[2] = "次のプラグインへ";
    rows[3] = "選んだ構成で導入する →";
  } else if (menuPage == 9) {
    uint8_t state;
    {
      std::lock_guard<std::mutex> guard(pluginMutex);
      state = pluginRequestState;
    }
    rows[0] = "PCの管理サーバーを起動";
    rows[1] = "本体を同じPCにUSB接続";
    rows[2] = "必要な物を取得して再起動";
    rows[3] = state == 1   ? "PCの受付を待っています"
              : state == 2 ? "PCで更新中です"
              : state == 3 ? "失敗: PCを確認して再試行"
                           : "この構成をPCで導入する";
  }
  if (memoryPage(menuPage)) {
    MemoryView fact;
    size_t count;
    int percent;
    bool ask;
    {
      std::lock_guard<std::mutex> guard(memoryMutex);
      count = memIndex.count;
      percent = int(memIndex.usage() * 100 + 0.5);
      ask = organizeMode == 1;
      if (memoryIndex >= int(count)) memoryIndex = 0;
      if (count) memoryViewLocked(memoryIndex, fact);
    }
    static const char* const kKindLabels[] = {"会話から: 本人のこと", "会話から: 習慣", "会話から: 好み",
                                              "会話から: できごと", "自分の気持ち"};
    if (menuPage == 11) {
      rows[0] = String("履歴と記憶: ") + (behavior.historyMode == 2 ? "ON" : "OFF");
      rows[1] = String("覚えている内容を見る（") + count + "件・" + percent + "%）";
      rows[2] = "今すぐ記憶を整理する";
      rows[3] = String("75%をこえたら: ") + (ask ? "確認する" : "自動で整理");
    } else if (menuPage == 12) {
      rows[0] = count ? String(memoryIndex + 1) + "/" + count + " " +
                            (fact.pinned ? "覚えてと頼まれた内容" : kKindLabels[fact.kind < 5 ? fact.kind : 0])
                      : "まだ記憶はありません";
      rows[1] = count ? fact.text : "会話で少しずつ覚えます";
      rows[2] = "次の記憶を見る";
      rows[3] = "この記憶を削除する →";
    } else {
      rows[0] = fact.text;
      rows[1] = "この記憶だけを削除します";
      rows[2] = "削除する";
      rows[3] = "削除せず戻る";
    }
    if (!scv_features::has(scv_features::Memory)) {
      rows[0] = "記憶プラグインは未導入";
      rows[1] = "情報 → プラグインで追加";
      rows[2] = "";
      rows[3] = "";
    }
  }
  d.startWrite();
  d.fillScreen(TFT_BLACK);
  d.fillRect(0, 0, d.width(), 28, TFT_DARKGREY);
  d.setFont(&fonts::lgfxJapanGothic_16);
  d.setTextDatum(MC_DATUM);
  const char* tabs[] = {"会話", "マイク", "表示", "情報", "記憶"};
  const int tab = menuTab(menuPage);
  for (int i = 0; i < 5; ++i) {
    if (i == tab) d.fillRect(i * 64, 0, 64, 28, TFT_DARKGREEN);
    d.setTextColor(TFT_WHITE, i == tab ? TFT_DARKGREEN : TFT_DARKGREY);
    d.drawString(tabs[i], i * 64 + 32, 14);
  }
  for (int i = 0; i < kMenuCount; ++i) {
    int y = kMenuRowsY0 + i * kMenuRowH;
    bool readOnly = (menuPage == 4 && i == 0) || (menuPage == 10 && i < 4) ||
                    (menuPage == 5 && i > 0 && i < 4) ||
                    (sensorPage(menuPage) && sensorPageEvent(menuPage, i) >= 0 &&
                     !sensorAvailable(sensorPageEvent(menuPage, i))) ||
                    (menuPage == 8 && i == 0) || (menuPage == 9 && i < 3) ||
                    ((menuPage == 12 || menuPage == 13) && i < 2) ||
                    (menuPage == kFollowPage && ((i < 3 && !scv_features::has(scv_features::LiveVoice)) ||
                                                (i < 2 && behavior.wakeOnly)));
    uint16_t bg = i == 4 ? TFT_DARKGREEN : readOnly ? TFT_BLACK : TFT_NAVY;
    d.fillRoundRect(8, y, d.width() - 16, kMenuRowH - 6, 6, bg);
    d.setTextColor(TFT_WHITE, bg);
    bool clipped = false;
    while (d.textWidth(rows[i].c_str()) > 278 && rows[i].length()) {
      rows[i] = memoryClip(rows[i], rows[i].length() - 1);
      clipped = true;
    }
    if (clipped) rows[i] += "…";
    d.setTextDatum(ML_DATUM);
    d.drawString(rows[i].c_str(), 18, y + (kMenuRowH - 6) / 2);
  }
  d.endWrite();
}
void menuClose(bool sleeping = false) {
  if (micSaveError()) updateMicSettings(micSnapshot());
  if (screenSaveError()) updateScreenSettings(screenSnapshot());
  micSettingsTick();
  screenSettingsTick();
  behaviorTick(true);
  inMenu = false;
  resetProactiveTimer();
  avatarFrameGate.resume();
  poseReset();
  const bool resume = menuResumeAutonomy;
  menuResumeAutonomy = false;  // 「今すぐ眠る」で閉じても、次にメニューを閉じたときに再開しない
  if (sleeping) {
    requestSleep();
    behaviorTick(false);
  } else {
    if (resume && behaviorSnapshot().autonomyMode) autonomyPaused = false;
    say((micSaveError() || screenSaveError() || behaviorSaveFailed) ? "設定を保存できませんでした"
                                                                    : "せっていを ほぞんしたよ");
  }
}
uint16_t nextChoice(uint16_t value, const uint16_t* choices, size_t count) {
  for (size_t i = 0; i < count; ++i)
    if (value == choices[i]) return choices[(i + 1) % count];
  return choices[0];
}
void menuApply() {
  if (menuIndex == 4) {
    menuClose();
    return;
  }
  auto behavior = behaviorSnapshot();
  const auto shown = behavior;
  // 項目を変えたときだけ保存する（ほかの画面へ進む行で、同じ設定を書き直さない）
  auto commit = [&] {
    if (memcmp(&behavior, &shown, sizeof(behavior))) updateBehavior(behavior);
  };
  if (menuPage == 0) {
    if (menuIndex == 0) backendLocal = !backendLocal;
    if (menuIndex == 1 && scv_features::has(scv_features::Microphone))
      behavior.voiceMode = (behavior.voiceMode + 1) % (scv_features::has(scv_features::LiveVoice) ? 4 : 2);
    if (menuIndex == 2) behavior.historyMode = (behavior.historyMode + 1) % 3;
    if (menuIndex == 3) menuPage = kFollowPage;
    commit();
  } else if (menuPage == kFollowPage) {
    const uint16_t minutes[] = {1, 3, 5, 10};
    const bool live = scv_features::has(scv_features::LiveVoice);
    if (menuIndex == 0 && live && !behavior.wakeOnly) behavior.followMode = (behavior.followMode + 1) % 3;
    if (menuIndex == 1 && live && !behavior.wakeOnly) behavior.followMinutes = nextChoice(behavior.followMinutes, minutes, 4);
    if (menuIndex == 2 && live) behavior.wakeOnly ^= 1;
    commit();
    if (menuIndex == 3) menuPage = 7;
  } else if (menuPage == 1 || menuPage == 3 || menuPage == kMicSourcePage) {
    if (!scv_features::has(scv_features::Microphone)) return;
    auto mic = micSnapshot();
    if (menuPage == kMicSourcePage) {
      if (menuIndex == 0) mic.source = scv_mic::Source::Internal;
      if (menuIndex == 1) mic.source = scv_mic::Source::PdmB;
      if (menuIndex == 2) { const auto source = mic.source; mic = {}; mic.source = source; }
      if (menuIndex == 3) menuPage = 1;
    } else if (menuPage == 3) {
      if (menuIndex == 0) mic.silenceMs = mic.silenceMs >= 5000 ? 500 : mic.silenceMs + 250;
      if (menuIndex == 1) mic.waitStartMs = mic.waitStartMs >= 10000 ? 1000 : mic.waitStartMs + 1000;
      if (menuIndex == 2) mic.maxRecordMs = mic.maxRecordMs >= 20000 ? 4000 : mic.maxRecordMs + 1000;
      if (menuIndex == 3) menuPage = 1;
    } else {
      if (menuIndex == 0) mic.gain = mic.gain >= 300 ? 50 : mic.gain + 25;
      if (menuIndex == 1) mic.sensitivity = mic.sensitivity >= 5 ? 1 : mic.sensitivity + 1;
      if (menuIndex == 2) menuPage = 3;
      if (menuIndex == 3) menuPage = kMicSourcePage;
    }
    updateMicSettings(mic);
    micSettingsTick();
  } else if (menuPage == 2) {
    auto screen = screenSnapshot();
    if (menuIndex == 0) screen.fontSize = screen.fontSize >= 24 ? 12 : screen.fontSize + 4;
    if (menuIndex == 1) screen.width = screen.width >= 280 ? 160 : screen.width + 60;
    if (menuIndex == 2) screen.speed = screen.speed == 20 ? 38 : screen.speed == 38 ? 60 : 20;
    if (menuIndex == 3) menuPage = 6;
    updateScreenSettings(screen);
    screenSettingsTick();
  } else if (menuPage == 4) {
    if (menuIndex == 1) menuPage = 10;
    if (menuIndex == 2) menuPage = 5;
    if (menuIndex == 3) menuPage = 8;
  } else if (menuPage == 5) {
    if (menuIndex == 0) usagePeriod = (usagePeriod + 1) % 4;
  } else if (menuPage == 6) {
    const uint16_t times[] = {30, 60, 180, 300, 600}, dims[] = {5, 10, 20, 30};
    if (menuIndex == 0) behavior.sleepEnabled = !behavior.sleepEnabled;
    if (menuIndex == 1) behavior.sleepAfter = nextChoice(behavior.sleepAfter, times, 5);
    if (menuIndex == 2) behavior.dimPercent = nextChoice(behavior.dimPercent, dims, 4);
    commit();
    if (menuIndex == 3) {
      menuClose(true);
      return;
    }
  } else if (menuPage == 7) {
    const uint16_t times[] = {15, 30, 60, 180, 300};
    if (menuIndex == 0)
      behavior.autonomyMode = (behavior.autonomyMode + 1) % (scv_features::has(scv_features::Motion) ? 3 : 2);
    if (menuIndex == 1) behavior.autonomyInterval = nextChoice(behavior.autonomyInterval, times, 5);
    commit();
    if (menuIndex == 2 && behavior.autonomyMode) {
      menuResumeAutonomy = !menuResumeAutonomy;
      resetProactiveTimer();
    }
    if (menuIndex == 3) menuPage = kSensorPage;
  } else if (sensorPage(menuPage)) {
    const int event = sensorPageEvent(menuPage, menuIndex);
    if (menuPage == kSensorPage && menuIndex == 3) {
      menuPage = kSensorPage2;
    } else if (event >= 0 && sensorAvailable(event)) {
      // 導入していない機能を使う動作（音声なしの「起きて聞く」など）は飛ばす。
      uint16_t& action = behavior.sensorActions[event];
      do action = (action + 1) % scv_sensor::kActionCount;
      while (installedSensorAction(action) != action);
      commit();
    }
  } else if (menuPage == 8) {
    if (menuIndex == 1) togglePlugin();
    if (menuIndex == 2) pluginIndex = (pluginIndex + 1) % 11;
    if (menuIndex == 3) menuPage = 9;
  } else if (menuPage == 9 && menuIndex == 3)
    queuePluginInstall();
  else if (memoryPage(menuPage) && scv_features::has(scv_features::Memory)) {
    if (menuPage == 11) {
      if (menuIndex == 0) {
        behavior.historyMode = behavior.historyMode == 2 ? 1 : 2;
        commit();
      }
      if (menuIndex == 1) {
        menuPage = 12;
        memoryIndex = 0;
      }
      if (menuIndex == 2) organizeMemory();
      if (menuIndex == 3) setOrganizeMode(organizeMode ? 0 : 1);
    } else if (menuPage == 12) {
      if (menuIndex == 2) ++memoryIndex;
      if (menuIndex == 3) {
        std::lock_guard<std::mutex> guard(memoryMutex);
        MemoryView view;
        if (memIndex.count && memoryViewLocked(memoryIndex, view)) {
          memoryDeleteId = view.id;
          menuPage = 13;
        }
      }
    } else {
      if (menuIndex == 2) {
        // 確認中に整理や管理画面の削除で並びが変わったら、表示と違う記憶を消さずに一覧へ戻る。
        uint32_t id = 0;
        {
          std::lock_guard<std::mutex> guard(memoryMutex);
          MemoryView view;
          if (memoryViewLocked(memoryIndex, view)) id = view.id;
        }
        if (id && id == memoryDeleteId) forgetFact(id);
        memoryDeleteId = 0;
        menuPage = 12;
      }
      if (menuIndex == 3) menuPage = 12;
    }
    memoryTick();
  }
  behaviorTick(true);
  drawMenuPanel();
}
void menuTouch(int x, int y) {
  if (x >= 0 && x < 320 && y >= 0 && y < 28) {
    const int tabs[] = {0, 1, 2, 4, 11};
    menuPage = tabs[x / 64];
    drawMenuPanel();
    return;
  }
  menuIndex = scv_mic::menuRow(x, y);
  if (menuIndex >= 0) menuApply();
}
void menuMicTick() {
  if (!inMenu) return;
  static uint32_t last = 0;
  if (millis() - last < 1000) return;
  last = millis();
  drawMenuPanel();
}
bool configUsable() {
#ifdef SCV_EXAMPLE_CONFIG
  return false;
#else
  return strlen(SCV_WIFI_SSID) > 0;
#endif
}
}  // namespace
