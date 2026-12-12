#pragma once

// PCなしで話し相手を名前で呼ぶための顔照合（RapidAPI AI All-in-One、任意）。
// - 本体に残すのは、ランダムな登録ID・呼び名・RapidAPIの顔IDだけ。写真は保存しない。
// - RapidAPIへ送るのは、顔の登録時と、会話を始めたときのカメラ画像1枚。
//   呼び名は送らず、ランダムな登録IDで照合する。
// - 生体かどうか（写真でないか）は確かめない。本人確認や解錠には使わない。
// 状態はArduinoループだけが触る（音声・管理画面の会話はどちらもループで処理する）。
//
// 2026-12 に実APIで確かめた仕様:
// - 本文は multipart/form-data か application/x-www-form-urlencoded だけ（JSONは不可）。
// - 失敗しても HTTP 200 で {"statusCode":200,"body":{"error":"..."}} を返すことがある。
// - 失敗した呼び出しも2クレジット使う。残りは x-ratelimit-credits-remaining。
namespace {

constexpr const char* kFaceHost = "ai-all-in-one.p.rapidapi.com";
constexpr int kFaceApiError = 422;  // body.error のときに返す内部の状態番号

struct FacePerson {
  String id, name, faceId;
};
FacePerson facePeople[scv_voice::kFaceMaxPeople];
size_t facePeopleCount = 0;
String faceRepository, faceLastError;
bool faceRepositoryReady = false, faceLoaded = false;
int32_t faceCredits = -1;       // RapidAPIが返した今期の残りクレジット。-1は不明。
uint32_t faceQuotaResetAt = 0;  // 残りが戻るUNIX時刻。0は不明。
uint32_t faceMonth = 0, faceSearches = 0;
String faceKnownName;
uint32_t faceKnownAt = 0;
bool faceKnown = false;

bool cloudFaceConfigured() {
  return scv_features::has(scv_features::Camera) && strlen(SCV_RAPIDAPI_KEY) > 0 && SCV_FACE_ID;
}

void faceSave() {
  ScvJsonDocument doc;
  doc["repository"] = faceRepository;
  doc["ready"] = faceRepositoryReady;
  doc["credits"] = faceCredits;
  doc["reset_at"] = faceQuotaResetAt;
  doc["month"] = faceMonth;
  doc["searches"] = faceSearches;
  JsonArray people = doc["people"].to<JsonArray>();
  for (size_t i = 0; i < facePeopleCount; ++i) {
    JsonObject person = people.add<JsonObject>();
    person["id"] = facePeople[i].id;
    person["name"] = facePeople[i].name;
    person["face"] = facePeople[i].faceId;
  }
  String saved;
  serializeJson(doc, saved);
  if (!prefs.putString("cface_v1", saved)) Serial.println("SCV_FACE save failed");
}

String randomHex(size_t bytes) {
  String out;
  char part[3];
  for (size_t i = 0; i < bytes; ++i) {
    snprintf(part, sizeof(part), "%02x", static_cast<unsigned>(esp_random() & 0xff));
    out += part;
  }
  return out;
}

void faceLoad() {
  if (faceLoaded) return;
  faceLoaded = true;
  ScvJsonDocument doc;
  if (!deserializeJson(doc, prefs.getString("cface_v1", "{}"))) {
    faceRepository = doc["repository"] | "";
    faceRepositoryReady = doc["ready"] | false;
    faceCredits = doc["credits"] | -1;
    faceQuotaResetAt = doc["reset_at"] | 0u;
    faceMonth = doc["month"] | 0u;
    faceSearches = doc["searches"] | 0u;
    for (JsonObject person : doc["people"].as<JsonArray>()) {
      if (facePeopleCount >= scv_voice::kFaceMaxPeople) break;
      FacePerson& entry = facePeople[facePeopleCount];
      entry.id = person["id"] | "";
      entry.name = person["name"] | "";
      entry.faceId = person["face"] | "";
      if (entry.id.length() && entry.name.length() && entry.faceId.length()) ++facePeopleCount;
    }
  }
  // 推測されにくい保管場所名。呼び名や本体の識別子は含めない。
  if (faceRepository.isEmpty()) {
    faceRepository = "akfw-" + randomHex(8);
    faceRepositoryReady = false;
    faceSave();
  }
}

// 月の照合回数と、残りクレジットの期限切れを反映する。
void faceQuotaTick() {
  const uint32_t month = monthKey();
  if (month && month != faceMonth) {
    faceMonth = month;
    faceSearches = 0;
    if (!faceQuotaResetAt) faceCredits = -1;  // 戻る時刻が不明なら月替わりで確かめ直す
  }
  const time_t now = time(nullptr);
  if (faceQuotaResetAt && now >= 1704067200 && static_cast<uint32_t>(now) >= faceQuotaResetAt) {
    faceCredits = -1;
    faceQuotaResetAt = 0;
  }
}

// AI All-in-Oneへ送り、{"statusCode":..., "body":{...}} の body を out に入れる。
// 戻り値: 200=成功、kFaceApiError=body.error、その他=HTTPの状態番号。
int facePost(const char* path, const String& contentType, const uint8_t* body, size_t len,
             ScvJsonDocument& out) {
  const Endpoint ep = {true, kFaceHost, 443, path, "", ""};
  HttpHeaders headers;
  headers.add("x-rapidapi-key", SCV_RAPIDAPI_KEY);
  headers.add("x-rapidapi-host", kFaceHost);
  const char* quotaHeaders[] = {"x-ratelimit-credits-remaining", "x-ratelimit-credits-reset"};
  String response, quota[2];
  const int status =
      httpPost(ep, contentType.c_str(), body, len, response, &headers, quotaHeaders, 2, quota);
  if (quota[0].length()) faceCredits = quota[0].toInt();
  const time_t now = time(nullptr);
  if (quota[1].length() && now >= 1704067200) faceQuotaResetAt = static_cast<uint32_t>(now) + quota[1].toInt();
  faceLastError = "";
  if (status <= 0) return status;
  ScvJsonDocument doc;
  if (deserializeJson(doc, response)) return status == 200 ? 502 : status;
  int inner = doc["statusCode"] | status;
  if (doc["body"].is<JsonObject>()) out.set(doc["body"]);
  else out.set(doc);
  faceLastError = out["error"] | "";
  if (faceLastError.isEmpty() && inner != 200) faceLastError = out["message"] | "";
  if (faceLastError.length() && inner == 200) inner = kFaceApiError;
  if (inner != 200)
    Serial.printf("SCV_FACE %s status=%d/%d credits=%ld %s\n", path, status, inner,
                  static_cast<long>(faceCredits), faceLastError.c_str());
  return status == 200 ? inner : status;
}

// 英数字とハイフンだけの値（保管場所名・顔ID）を送る。URLエンコードは不要。
int facePostForm(const char* path, const String& form, ScvJsonDocument& out) {
  return facePost(path, "application/x-www-form-urlencoded", reinterpret_cast<const uint8_t*>(form.c_str()),
                  form.length(), out);
}

// multipart: 文字の欄と、最後にJPEG画像。
int facePostImage(const char* path, const String fields[][2], size_t fieldCount, const uint8_t* jpeg,
                  size_t jpegLen, ScvJsonDocument& out) {
  const String boundary = "----akfw" + randomHex(8);
  String head;
  for (size_t i = 0; i < fieldCount; ++i) {
    head += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + fields[i][0] + "\"\r\n\r\n" +
            fields[i][1] + "\r\n";
  }
  head += "--" + boundary +
          "\r\nContent-Disposition: form-data; name=\"image\"; filename=\"camera.jpg\"\r\n"
          "Content-Type: image/jpeg\r\n\r\n";
  const String tail = "\r\n--" + boundary + "--\r\n";
  const size_t length = head.length() + jpegLen + tail.length();
  uint8_t* body = static_cast<uint8_t*>(ps_malloc(length));
  if (!body) return -1;
  memcpy(body, head.c_str(), head.length());
  memcpy(body + head.length(), jpeg, jpegLen);
  memcpy(body + head.length() + jpegLen, tail.c_str(), tail.length());
  const int status = facePost(path, String("multipart/form-data; boundary=") + boundary, body, length, out);
  free(body);
  return status;
}

bool faceCreateRepository() {
  ScvJsonDocument result;
  const int status = facePostForm("/v1/create-facial-repository", "repository_id=" + faceRepository, result);
  // 以前に作成済みなら、そのまま使う。
  faceRepositoryReady = status == 200 || faceLastError.indexOf("already") >= 0;
  faceSave();
  return faceRepositoryReady;
}

FacePerson* findFacePerson(const String& name) {
  for (size_t i = 0; i < facePeopleCount; ++i)
    if (facePeople[i].name == name) return &facePeople[i];
  return nullptr;
}

String faceNameForId(const String& id) {
  for (size_t i = 0; i < facePeopleCount; ++i)
    if (facePeople[i].id == id) return facePeople[i].name;
  return String();
}

bool faceCallPossible() {
  faceQuotaTick();
  return scv_voice::faceCallAllowed(faceCredits);
}

// 会話の相手を照合する。asked=true は「わたしはだれ？」と聞かれたとき。
String cloudFaceIdentify(bool asked) {
  if (!cloudFaceConfigured()) return String();
  faceLoad();
  if (!facePeopleCount) {
    if (asked) say("まだ顔を覚えていないよ。「顔を覚えて、なまえ」と言ってね。");
    return String();
  }
  if (!asked && scv_voice::faceStillKnown(millis(), faceKnownAt, faceKnown)) return faceKnownName;
  if (!faceRepositoryReady) {
    // RapidAPI 側の保管場所が消えていた。照合しても見つからないので、覚え直すまでクレジットを使わない。
    if (asked) say("顔の保管場所が見つからないよ。顔を覚え直してね。");
    return String();
  }
  faceQuotaTick();
  if (!scv_voice::faceSearchAllowed(faceCredits, faceSearches)) {
    if (asked) say("今月の顔の照合回数を使い切ったよ。");
    return String();
  }
  uint8_t* jpeg = nullptr;
  size_t jpegLen = 0;
  if (!captureCameraJpeg(&jpeg, &jpegLen, true, 80)) return String();
  const String fields[][2] = {{"repository_id", faceRepository}};
  ScvJsonDocument result;
  const int status = facePostImage("/v1/search-face-in-repository", fields, 1, jpeg, jpegLen, result);
  free(jpeg);
  // 画像を送り終えた後の失敗（応答の途中で切れた・応答が来ない）も、課金された回数として数え、
  // 結果も同じ時間だけ使う（弱い Wi-Fi で毎回30秒待って送り直さない）。
  const bool sent = status > 0 || status == HTTPC_ERROR_CONNECTION_LOST || status == HTTPC_ERROR_NO_HTTP_SERVER ||
                    status == HTTPC_ERROR_READ_TIMEOUT;
  if (sent) ++faceSearches;
  if (faceLastError.indexOf("exist") >= 0 && faceLastError.indexOf("already") < 0) faceRepositoryReady = false;
  String name, bestId;
  double best = 0;
  if (status == 200) {
    for (JsonObject match : result["FaceMatches"].as<JsonArray>()) {
      const double similarity = match["Similarity"] | 0.0;
      if (similarity > best) {
        best = similarity;
        bestId = match["ExternalImageId"] | "";
      }
    }
    if (best >= scv_voice::kFaceMinSimilarity) name = faceNameForId(bestId);
  }
  Serial.printf("SCV_FACE search status=%d similarity=%.1f known=%d credits=%ld\n", status, best,
                name.length() > 0, static_cast<long>(faceCredits));
  // 顔が映らなかった場合も、クレジットを節約するため同じ時間だけ結果を使う。
  if (sent) {
    faceKnown = true;
    faceKnownName = name;
    faceKnownAt = millis();
  }
  faceSave();
  return name;
}

String cleanFaceName(String name) {
  trimSpeech(name);
  for (const char* tail : {"さん", "ちゃん", "くん", "です", "だよ"}) {
    if (name.endsWith(tail) && name.length() > strlen(tail)) name.remove(name.length() - strlen(tail));
  }
  trimSpeech(name);
  return validLabel(name) && name.length() <= 48 ? name : String();
}

void cloudFaceEnroll(const String& name) {
  faceLoad();
  if (findFacePerson(name)) {
    say(name + "さんの顔はもう覚えているよ。覚え直すときは、先に忘れてね。");
    return;
  }
  if (facePeopleCount >= scv_voice::kFaceMaxPeople) {
    say("覚えられる顔は8人までだよ。だれかの顔を忘れてね。");
    return;
  }
  if (!faceCallPossible()) {
    say("RapidAPIの今期のクレジットを使い切ったよ。");
    return;
  }
  moodThinking();
  if (!faceRepositoryReady && !faceCreateRepository()) {
    moodSad();
    say("顔の保管場所を作れなかったよ。RapidAPIのキーと購読を確認してね。");
    return;
  }
  if (!faceCallPossible()) {  // 保管場所を作った分で残りが尽きたら、保存は送らない
    moodSad();
    say("RapidAPIの今期のクレジットを使い切ったよ。");
    return;
  }
  say("カメラを見てね…");
  delay(1500);
  uint8_t* jpeg = nullptr;
  size_t jpegLen = 0;
  if (!captureCameraJpeg(&jpeg, &jpegLen, true, 85)) {
    moodSad();
    say("カメラが使えないよ。");
    return;
  }
  const String id = "p" + randomHex(6);
  const String fields[][2] = {{"repository_id", faceRepository}, {"external_id", id}, {"max_faces", "1"}};
  ScvJsonDocument result;
  int status = facePostImage("/v1/save-face-in-repository", fields, 3, jpeg, jpegLen, result);
  // 保管場所が消えていた場合は、作り直して1回だけやり直す。
  if (status == kFaceApiError && faceLastError.indexOf("exist") >= 0 && faceLastError.indexOf("already") < 0 &&
      faceCallPossible() && faceCreateRepository() && faceCallPossible()) {
    result.clear();
    status = facePostImage("/v1/save-face-in-repository", fields, 3, jpeg, jpegLen, result);
  }
  free(jpeg);
  const String faceId = result["FacesId"][0] | "";
  if (status != 200 || faceId.isEmpty()) {
    faceSave();
    moodSad();
    say(status == 200 || status == kFaceApiError ? String("顔が見つからなかったよ。カメラの正面で、もう一度言ってね。")
                                                 : String("顔を覚えられなかったよ（") + status + "）。");
    return;
  }
  FacePerson& person = facePeople[facePeopleCount++];
  person.id = id;
  person.name = name;
  person.faceId = faceId;
  faceKnown = true;
  faceKnownName = name;
  faceKnownAt = millis();
  faceSave();
  moodHappy();
  nod(1);
  say(name + "さんの顔を覚えたよ。");
}

void cloudFaceForget(const String& name) {
  faceLoad();
  FacePerson* person = findFacePerson(name);
  if (!person) {
    say(name + "さんの顔は覚えていないよ。");
    return;
  }
  if (!faceCallPossible()) {
    say("RapidAPIの今期のクレジットを使い切ったので、まだ消せないよ。");
    return;
  }
  ScvJsonDocument result;
  const int status = facePostForm("/v1/delete-face-from-repository",
                                  "repository_id=" + faceRepository + "&face_ids=" + person->faceId, result);
  // 保管場所ごと無くなっていれば、RapidAPI側に残る顔はない。
  const bool gone = faceLastError.indexOf("exist") >= 0 && faceLastError.indexOf("already") < 0;
  if (status != 200 && !gone) {
    faceSave();
    say(String("顔を消せなかったよ（") + status + "）。");
    return;
  }
  *person = facePeople[--facePeopleCount];
  facePeople[facePeopleCount] = FacePerson();
  faceKnown = false;
  faceSave();
  say(name + "さんの顔を忘れたよ。");
}

void cloudFaceForgetAll() {
  faceLoad();
  if (!faceRepositoryReady && !facePeopleCount) {
    say("覚えている顔はないよ。");
    return;
  }
  if (!faceCallPossible()) {
    say("RapidAPIの今期のクレジットを使い切ったので、まだ消せないよ。");
    return;
  }
  ScvJsonDocument result;
  const int status = facePostForm("/v1/delete-facial-repository", "repository_id=" + faceRepository, result);
  const bool gone = faceLastError.indexOf("exist") >= 0 && faceLastError.indexOf("already") < 0;
  if (status != 200 && !gone) {
    faceSave();
    say(String("顔の保管場所を消せなかったよ（") + status + "）。");
    return;
  }
  for (size_t i = 0; i < facePeopleCount; ++i) facePeople[i] = FacePerson();
  facePeopleCount = 0;
  faceRepositoryReady = false;
  faceKnown = false;
  faceSave();
  say("覚えていた顔をぜんぶ忘れたよ。");
}

// 「顔を覚えて、ひろ」「ひろの顔を忘れて」「顔をぜんぶ忘れて」。
bool cloudFaceCommand(const String& text) {
  if (!cloudFaceConfigured()) return false;
  String spoken = text;
  trimSpeech(spoken);
  for (const char* all : {"顔をぜんぶ忘れて", "顔を全部忘れて", "かおをぜんぶわすれて"}) {
    if (spoken == all) {
      cloudFaceForgetAll();
      return true;
    }
  }
  const char* phrases[2][3] = {{"顔を覚えて", "かおをおぼえて", "顔をおぼえて"},
                               {"顔を忘れて", "かおをわすれて", "顔をわすれて"}};
  for (int action = 0; action < 2; ++action) {
    for (const char* phrase : phrases[action]) {
      String name;
      const String suffix = String("の") + phrase;
      if (spoken.startsWith(phrase)) name = spoken.substring(strlen(phrase));
      else if (spoken.endsWith(suffix)) name = spoken.substring(0, spoken.length() - suffix.length());
      else continue;
      name = cleanFaceName(name);
      if (name.isEmpty()) {
        say(action == 0 ? "「顔を覚えて、なまえ」のように言ってね。" : "「なまえの顔を忘れて」のように言ってね。");
      } else if (action == 0) {
        cloudFaceEnroll(name);
      } else {
        cloudFaceForget(name);
      }
      return true;
    }
  }
  return false;
}

}  // namespace
