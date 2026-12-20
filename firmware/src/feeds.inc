// Included in main.cpp after the legacy catalog and display helpers.
// Keep the index and card definitions in PSRAM. Timer ticks never write flash.
struct FeedAllocator {
    void* allocate(size_t n) { return ps_malloc(n); }
    void deallocate(void* p) { free(p); }
    void* reallocate(void* p, size_t n) { return ps_realloc(p,n); }
};
using FeedDoc = BasicJsonDocument<FeedAllocator>;
constexpr size_t FeedBytes = 65536;
constexpr size_t LibraryBytes = 98304;
constexpr auto FeedPath = "/feeds.json";
std::unique_ptr<FeedDoc> book, definitions;
String visibleKey;
uint32_t feedDeadline = 0;
bool feedTimer = false;

JsonVariantConst definition(JsonArrayConst rows, const char* key) {
    if (key && *key) for (JsonVariantConst entry : rows)
        if (!strcmp(entry["libraryKey"] | "", key)) return entry;
    return {};
}

int keyIndex(JsonArrayConst keys, const char* key) {
    int i = 0;
    if (key && *key) for (auto item : keys) {
        if (item == key) return i;
        ++i;
    }
    return -1;
}

bool feedUses(const String& key) {
    if (book) for (auto lane : (*book)["feeds"].as<JsonArrayConst>())
        if (keyIndex(lane["keys"],key.c_str()) >= 0) return true;
    return false;
}

JsonObjectConst activeFeed() {
    return (*book)["feeds"][(*book)["active"].as<size_t>()].as<JsonObjectConst>();
}

void resetFeedTimer() {
    feedTimer = false;
    if (!book) return;
    auto feed = activeFeed();
    uint32_t seconds = feed["seconds"];
    if (seconds && feed["keys"].size() > 1) {
        feedTimer = true;
        feedDeadline = millis() + seconds * 1000U;
    }
}

void showFeedCard(const char* key = nullptr) {
    auto feed = activeFeed();
    auto keys = feed["keys"].as<JsonArrayConst>();
    if (keyIndex(keys,key) < 0) key = feed["pin"] | "";
    if (keyIndex(keys,key) < 0) key = keys[0] | "";
    auto card = definition(definitions->as<JsonArrayConst>(),key);
    visibleKey = card.isNull() ? "" : key;
    if (!card.isNull()) showStatus(card);
    else {
        StaticJsonDocument<256> blank;
        blank["statusText"] = feed["name"] | "HairClip";
        showStatus(blank.as<JsonVariantConst>());
    }
    resetFeedTimer();
}

void stepFeed() {
    auto keys = activeFeed()["keys"].as<JsonArrayConst>();
    if (!keys.size()) return;
    int pos = keyIndex(keys,visibleKey.c_str());
    showFeedCard(keys[(pos + 1) % keys.size()]);
}

bool validateBook(JsonVariantConst input, JsonArrayConst rows) {
    auto lanes = input["feeds"].as<JsonArrayConst>();
    if (lanes.size() < 2 || !input["active"].is<unsigned>() || input["active"].as<unsigned>() >= lanes.size())
        return false;
    size_t n = 0;
    for (auto lane : lanes) {
        String name = lane["name"] | "";
        name.trim();
        if (!name.length() || name.length() > 120 || (n == 0 && name != "Основная") ||
            (n == 1 && name != "Настроения")) return false;
        for (size_t j=0; j<n; ++j) if (lanes[j]["name"] == name) return false;
        ++n;
        if (!lane["seconds"].is<uint32_t>() || lane["seconds"].as<uint32_t>() > INT32_MAX / 1000 ||
            !lane["interval"].is<uint32_t>() || !lane["interval"].as<uint32_t>() ||
            lane["interval"].as<uint32_t>() > INT32_MAX / 1000) return false;
        auto keys = lane["keys"].as<JsonArrayConst>();
        if (keys.isNull() || (!lane["pin"].isNull() && keyIndex(keys,lane["pin"]) < 0)) return false;
        int i=0;
        for (auto key : keys) {
            if (!key.is<const char*>() || keyIndex(keys,key) != i++ || definition(rows,key).isNull()) return false;
        }
    }
    return true;
}

// Import the two existing lists once. Leave their original files intact.
// Save missing definitions first so a reset between renames can safely retry.
bool importFeeds(FeedDoc& index, FeedDoc& library) {
    auto rows = library.as<JsonArray>();
    auto lanes = index.createNestedArray("feeds");
    index["active"] = moods ? 1 : 0;
    index["revision"] = 1;
    const size_t before = rows.size();
    for (bool mood : {false,true}) {
        auto lane = lanes.createNestedObject();
        lane["name"] = mood ? "Настроения" : "Основная";
        lane["seconds"] = 0;
        lane["interval"] = 60;
        lane["pin"] = nullptr;
        auto keys = lane.createNestedArray("keys");
        DynamicJsonDocument old(DocumentBytes), pin(DocumentBytes);
        const auto path = catalogPath(mood);
        if (LittleFS.exists(path)) {
            if (!readState(old,path) || !old.is<JsonArray>()) return false;
        } else {
            auto list = old.to<JsonArray>();
            if (readState(pin,mood ? "/current-moods.json" : "/confirmed.json")) list.add(pin.as<JsonVariantConst>());
        }
        const int pinned = readState(pin,mood ? "/pin-moods.json" : "/pin-normal.json")
            ? laneIndex(old.as<JsonArrayConst>(),pin.as<JsonVariantConst>()) : -1;
        int pos = 0;
        for (JsonVariantConst card : old.as<JsonArrayConst>()) {
            if (!validStatus(card)) return false;
            int match = laneIndex(rows,card);
            String key;
            if (match >= 0) key = rows[match]["libraryKey"] | "";
            if (!key.length()) {
                key = card["media"].is<const char*>() ? String("file-") + card["media"].as<const char*>()
                                                       : String("legacy-") + cardRevision(card);
                if (!definition(rows,key.c_str()).isNull()) return false;
                if (!rows.add(card)) return false;
                rows[rows.size()-1]["libraryKey"] = key;
            }
            if (keyIndex(keys,key.c_str()) < 0) keys.add(key);
            if (pos++ == pinned) lane["pin"] = key;
        }
        if (old.overflowed()) return false;
    }
    if (index.overflowed() || library.overflowed() || !validateBook(index.as<JsonVariantConst>(),rows)) return false;
    if ((before != rows.size() || !LittleFS.exists("/library.json")) && !save(library,"/library.json")) return false;
    return save(index,FeedPath);
}

bool initFeeds() {
    if (!filesystem) return false;
    std::unique_ptr<FeedDoc> library(new FeedDoc(LibraryBytes)), index(new FeedDoc(FeedBytes));
    if (LittleFS.exists("/library.json")) {
        if (!readState(*library,"/library.json") || !library->is<JsonArray>()) return false;
    } else library->to<JsonArray>();
    if (LittleFS.exists(FeedPath)) {
        if (!readState(*index,FeedPath) || !validateBook(index->as<JsonVariantConst>(),library->as<JsonArrayConst>())) return false;
    } else if (!importFeeds(*index,*library)) return false;
    book = std::move(index);
    definitions = std::move(library);
    moods = (*book)["active"] == 1;
    return true;
}

// Every writer, including physical buttons, uses the same revision and atomic file.
bool commitFeeds(std::unique_ptr<FeedDoc>& update, const String& show = "", bool restart = false) {
    bool changed = restart || (*update)["active"] != (*book)["active"] ||
        (*update)["feeds"][(*update)["active"].as<unsigned>()]["name"] != activeFeed()["name"];
    (*update)["revision"] = (*book)["revision"].as<uint32_t>() + 1;
    if (update->overflowed() || !save(*update,FeedPath)) return false;
    book.swap(update);
    moods = (*book)["active"] == 1;
    if (show.length()) showFeedCard(show.c_str());
    else if (changed || keyIndex(activeFeed()["keys"],visibleKey.c_str()) < 0) showFeedCard();
    else resetFeedTimer();
    return true;
}

bool physicalFeedAction(bool pin) {
    std::unique_ptr<FeedDoc> update(new FeedDoc(FeedBytes));
    if (!update->set(book->as<JsonVariantConst>())) return false;
    unsigned active = (*book)["active"];
    if (pin) {
        if (keyIndex(activeFeed()["keys"],visibleKey.c_str()) < 0) return false;
        (*update)["feeds"][active]["pin"] = visibleKey;
    } else (*update)["active"] = (active+1) % (*book)["feeds"].size();
    return commitFeeds(update);
}

void feedsApi() {
    if (!editor()) return;
    if (!book) return error(503,"feeds_unavailable");
    if (server.method() == HTTP_GET) return reply(200,*book);
    if (maintenance::busy()) return error(409,"update_in_progress");
    std::unique_ptr<FeedDoc> update(new FeedDoc(FeedBytes));
    if (server.arg("plain").length() > FeedBytes || deserializeJson(*update,server.arg("plain")))
        return error(400,"invalid_feeds");
    if ((*update)["revision"] != (*book)["revision"]) return error(409,"feeds_changed");
    String show = (*update)["show"] | "";
    bool restart = (*update)["restart"] | false;
    update->remove("show");
    update->remove("restart");
    if (!validateBook(update->as<JsonVariantConst>(),definitions->as<JsonArrayConst>()) ||
        (show.length() && keyIndex((*update)["feeds"][(*update)["active"].as<unsigned>()]["keys"],show.c_str()) < 0))
        return error(400,"invalid_feeds");
    // Showing a different card within an unchanged feed is transient.
    if ((*update)["active"] == (*book)["active"] &&
        (*update)["feeds"].as<JsonArrayConst>() == (*book)["feeds"].as<JsonArrayConst>()) {
        if (show.length() || restart) showFeedCard(show.c_str());
    } else if (!commitFeeds(update,show,restart)) return error(507,"storage_write_failed");
    radioEnd = millis() + EditMs;
    reply(200,*book);
}

void reportFeeds() {
    if (!book) { Serial.println("FEEDS unavailable"); return; }
    Serial.print("FEEDS ");
    serializeJson(*book,Serial);
    Serial.printf("\nDISPLAY %s library=%u\n",visibleKey.c_str(),unsigned(definitions->size()));
}
