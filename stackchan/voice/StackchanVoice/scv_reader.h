#pragma once
#include <esp_http_client.h>
#include <esp_crt_bundle.h>
#include <memory>
#include <vector>
#include "scv_reader_text.h"

namespace {
void returnToFace(const String& message);

size_t selectedSource = 0, readerNext = 0;
std::string article;
std::vector<size_t> readerHistory;
bool articleClipped = false;

struct PageHeaders { String type, encoding; };

esp_err_t collectPageHeader(esp_http_client_event_t* event) {
  if (event->event_id == HTTP_EVENT_ON_HEADER && event->header_key && event->header_value) {
    auto& headers = *static_cast<PageHeaders*>(event->user_data);
    if (!strcasecmp(event->header_key, "Content-Type")) headers.type = event->header_value;
    if (!strcasecmp(event->header_key, "Content-Encoding")) headers.encoding = event->header_value;
  }
  return ESP_OK;
}

// 認証情報を持たない記事専用クライアント。IDF が chunked 転送を復号する。
String fetchArticle(const String& url) {
  if (!reader::httpsSource(url.c_str())) return "本体で読めるのは HTTPS の記事です";
  struct tm now;
  if (WiFi.status() != WL_CONNECTED || !getLocalTime(&now, 2500)) return "Wi-Fi と時刻を確認してね";
  constexpr size_t maxDownload = 64 * 1024;
  std::unique_ptr<char, decltype(&free)> data(static_cast<char*>(ps_malloc(maxDownload + 1)), &free);
  if (!data) return "記事用のメモリが足りません";
  PageHeaders headers;
  esp_http_client_config_t config{};
  config.url = url.c_str();
  config.crt_bundle_attach = esp_crt_bundle_attach;
  config.event_handler = collectPageHeader;
  config.user_data = &headers;
  config.timeout_ms = 3500;
  config.disable_auto_redirect = true;
  using Client = std::unique_ptr<esp_http_client, decltype(&esp_http_client_cleanup)>;
  Client client(esp_http_client_init(&config), &esp_http_client_cleanup);
  if (!client) return "通信を開始できません";
  esp_http_client_set_header(client.get(), "Accept", "text/html, text/plain");
  esp_http_client_set_header(client.get(), "Accept-Encoding", "identity");
  if (esp_http_client_open(client.get(), 0) != ESP_OK) return "HTTPS 接続に失敗しました";
  auto length = esp_http_client_fetch_headers(client.get());
  if (length < 0) return "ページ情報を受信できません";
  int status = esp_http_client_get_status_code(client.get());
  if (status != 200) return String("HTTP ") + status + "。元ページは QR から開けます";
  headers.type.toLowerCase();
  int delim = headers.type.indexOf(';');
  String mime = delim < 0 ? headers.type : headers.type.substring(0, delim);
  mime.trim();
  bool html = mime == "text/html";
  if (!html && mime != "text/plain") return "本体で読めるのは HTML とテキストです";
  int charset = headers.type.indexOf("charset=");
  if (charset >= 0) {
    String value = headers.type.substring(charset + 8);
    int end = value.indexOf(';');
    if (end >= 0) value.remove(end);
    value.replace("\"", ""); value.trim();
    if (value != "utf-8" && value != "utf8" && value != "us-ascii") return "この文字コードはスマホで開いてね";
  }
  if (headers.encoding.length() && !headers.encoding.equalsIgnoreCase("identity")) return "圧縮されたページはスマホで開いてね";
  size_t used = 0;
  uint32_t start = millis();
  while (used <= maxDownload) {
    if (millis() - start >= 12000) return "本文の受信がタイムアウトしました";
    int n = esp_http_client_read(client.get(), data.get() + used, std::min(size_t(2048), maxDownload + 1 - used));
    if (n < 0) return "本文の受信に失敗しました";
    if (!n) break;
    used += n;
  }
  if (length > 0 && used < static_cast<size_t>(std::min<int64_t>(length, maxDownload + 1))) return "通信が途中で切れました";
  if (used <= maxDownload && esp_http_client_is_chunked_response(client.get()) &&
      !esp_http_client_is_complete_data_received(client.get())) return "通信が途中で切れました";
  articleClipped = used > maxDownload;
  reader::View input(data.get(), std::min(used, maxDownload));
  if (!reader::validUtf8(input, articleClipped)) return "UTF-8 以外の本文はスマホで開いてね";
  article = reader::extract(input, html, 8192, articleClipped);
  return article.empty() ? "読める本文がありません。QR で開いてね" : "";
}

void drawSource(const String& notice = "") {
  auto& src = sources[selectedSource];
  panelTitle((String("検索の出典　") + (selectedSource + 1) + "/" + sourceCount).c_str());
  auto& d = M5.Display;
  // URL 長に見合う最低版から開始し、QR 作成時のスタック使用量を抑える。
  bool qr = src.url.length() <= 450;
  if (qr) {
    uint8_t version = src.url.length() <= 70 ? 4 : src.url.length() <= 150 ? 7 : src.url.length() <= 270 ? 10 : 14;
    d.qrcode(src.url.c_str(), 2, 37, 154, version, true);
  }
  const int inset = qr ? 160 : 8;
  int begin = src.url.indexOf("://") + 3, end = src.url.indexOf('/', begin);
  String text = src.url.substring(begin, end < 0 ? src.url.length() : end);
  text += "\n" + (notice.length() ? notice : src.title);
  if (!qr) text = "この長い URL は「スマホ・MCP」の QR を読み、スマホの「出典を表示」から開けます。\n" + text;
  selectReadingFont();
  TextRow rows[14]; int count;
  layoutRows(text.c_str(), 0, d.width() - inset - 4, rows, 150 / readingLineHeight(), count);
  paintRows(text.c_str(), rows, count, inset, 36);
  tile(0, 194, 106, 46, "閉じる", TFT_DARKGREEN);
  tile(106, 194, 108, 46, "本文を読む");
  tile(214, 194, 106, 46, "次の出典");
}

void openSources() {
  if (!sourceCount) { returnToFace("この回答には検索の出典がないよ"); return; }
  selectedSource = 0;
  appPage = AppPage::Sources;
  drawSource();
}

void drawReader() {
  String title = String("本文　") + readerHistory.size() + " ページ";
  if (articleClipped) title += "（抜粋）";
  panelTitle(title.c_str());
  selectReadingFont();
  TextRow rows[15]; int count;
  readerNext = layoutRows(article.c_str(), readerHistory.back(), 304, rows, 162 / readingLineHeight(), count);
  paintRows(article.c_str(), rows, count, 8, 28);
  tile(0, 194, 106, 46, "出典に戻る", TFT_DARKGREEN);
  tile(106, 194, 108, 46, "前へ", readerHistory.size() > 1 ? TFT_NAVY : TFT_DARKGREY);
  tile(214, 194, 106, 46, "次へ", readerNext < article.size() ? TFT_NAVY : TFT_DARKGREY);
}

void handleSourceTap(int x, int y) {
  if (y < 194) return;
  if (appPage == AppPage::Reader) {
    if (x < 106) {
      article = {}; readerHistory.clear();
      appPage = AppPage::Sources;
      drawSource();
    } else if (x < 214 && readerHistory.size() > 1) {
      readerHistory.pop_back(); drawReader();
    } else if (x >= 214 && readerNext < article.size()) {
      readerHistory.push_back(readerNext); drawReader();
    }
  } else if (x < 106) returnToFace(lastReply);
  else if (x < 214) {
    drawSource("本文を取得中…");
    String error = fetchArticle(sources[selectedSource].url);
    if (error.length()) { drawSource(error); return; }
    readerHistory.assign(1, 0);
    appPage = AppPage::Reader;
    drawReader();
  } else {
    selectedSource = (selectedSource + 1) % sourceCount;
    drawSource();
  }
}
}  // namespace
