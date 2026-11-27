// Structure Saver - mod do Geometry Dash (Geode)
// Zapisuje zaznaczone obiekty razem z kolorami kanalow (bez BG i Ground)
// i pozwala wkleic je do innego poziomu.

#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/ui/ScrollLayer.hpp>
#include <Geode/utils/file.hpp>
#include <matjson.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace geode::prelude;

// ------------------------------------------------------------
//  Pomocnicze funkcje
// ------------------------------------------------------------
namespace ss {

// Kanaly, ktore zapisujemy. Pomijamy:
// 1000 BG, 1001 Ground, 1009 Ground 2, 1013/1014 Middleground,
// 1005/1006 kolory gracza, 1007 LBG, 1010-1012 (Black/White/Lighter - stale).
bool isSavableChannel(int id) {
    if (id >= 1 && id <= 999) return true;
    return id == 1002 /* Line */ || id == 1003 /* 3DL */ || id == 1004 /* Obj */;
}

std::vector<std::string> split(std::string const& s, char d) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == d) { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

int toInt(std::string const& s) {
    return geode::utils::numFromString<int>(s).unwrapOr(0);
}

// "1_255_2_0_3_0_6_12_..." -> mapa klucz -> wartosc
std::map<std::string, std::string> parseColorString(std::string const& s) {
    std::map<std::string, std::string> m;
    auto parts = split(s, '_');
    for (size_t i = 0; i + 1 < parts.size(); i += 2) {
        m[parts[i]] = parts[i + 1];
    }
    return m;
}

std::filesystem::path structuresDir() {
    auto dir = Mod::get()->getSaveDir() / "structures";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string sanitizeName(std::string name) {
    std::string out;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ' ' || c == '(' || c == ')') out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty()) out = "budowla";
    if (out.size() > 40) out.resize(40);
    return out;
}

std::vector<std::filesystem::path> listStructures() {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator(structuresDir(), ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// Jesli nazwa jest zajeta, dopisuje (2), (3)...
std::string uniqueName(std::string const& base) {
    auto dir = structuresDir();
    std::string name = base;
    for (int i = 2; std::filesystem::exists(dir / (name + ".json")); i++) {
        name = fmt::format("{} ({})", base, i);
    }
    return name;
}

// Kanal, ktorego obiekt naprawde uzywa (0 = domyslny kanal obiektu)
int effectiveChannel(GJSpriteColor* c) {
    if (!c) return 0;
    return c->m_colorID != 0 ? c->m_colorID : c->m_defaultColorID;
}

// Wszystkie kanaly kolorow, ktore sa juz zajete w aktualnym poziomie
std::set<int> usedChannelsInLevel(LevelEditorLayer* lel) {
    std::set<int> used;

    // 1) kanaly uzyte przez obiekty
    for (auto obj : CCArrayExt<GameObject*>(lel->m_objects)) {
        used.insert(effectiveChannel(obj->m_baseColor));
        used.insert(effectiveChannel(obj->m_detailColor));
    }

    // 2) kanaly zdefiniowane w ustawieniach poziomu (kS38) i uzyte przez triggery
    std::string level = lel->getLevelString();
    auto objects = split(level, ';');
    for (size_t i = 0; i < objects.size(); i++) {
        auto parts = split(objects[i], ',');
        for (size_t k = 0; k + 1 < parts.size(); k += 2) {
            auto const& key = parts[k];
            auto const& val = parts[k + 1];
            if (i == 0 && key == "kS38") {
                for (auto const& entry : split(val, '|')) {
                    auto m = parseColorString(entry);
                    if (m.count("6")) used.insert(toInt(m["6"]));
                }
            }
            else if (key == "21" || key == "22" || key == "23" || key == "50") {
                used.insert(toInt(val));
            }
        }
    }
    return used;
}

// Zamienia numery kanalow (klucze 21 i 22) w stringu obiektow
std::string remapObjectString(std::string const& s, std::map<int, int> const& remap) {
    std::string out;
    for (auto const& obj : split(s, ';')) {
        if (obj.empty()) continue;
        auto parts = split(obj, ',');
        for (size_t i = 0; i + 1 < parts.size(); i += 2) {
            if (parts[i] == "21" || parts[i] == "22") {
                auto it = remap.find(toInt(parts[i + 1]));
                if (it != remap.end()) parts[i + 1] = std::to_string(it->second);
            }
        }
        std::string joined;
        for (size_t i = 0; i < parts.size(); i++) {
            if (i) joined += ',';
            joined += parts[i];
        }
        out += joined + ";";
    }
    return out;
}

// Zapis koloru kanalu w formacie GD ("1_r_2_g_3_b_...")
std::string colorActionToString(ColorAction* a, int id) {
    auto const& hsv = a->m_copyHSV;
    return fmt::format(
        "1_{}_2_{}_3_{}_4_{}_5_{}_6_{}_7_{}_9_{}_10_{}a{}a{}a{}a{}_17_{}",
        a->m_fromColor.r, a->m_fromColor.g, a->m_fromColor.b,
        a->m_playerColor,
        a->m_blending ? 1 : 0,
        id,
        a->m_fromOpacity,
        a->m_copyID,
        hsv.h, hsv.s, hsv.v,
        hsv.absoluteSaturation ? 1 : 0, hsv.absoluteBrightness ? 1 : 0,
        a->m_copyOpacity ? 1 : 0
    );
}

// ------------------------------------------------------------
//  ZAPIS
// ------------------------------------------------------------
bool saveSelection(EditorUI* ui, std::string const& rawName) {
    auto selected = ui->getSelectedObjects();
    if (!selected || selected->count() == 0) {
        Notification::create("Najpierw zaznacz jakies obiekty!", NotificationIcon::Warning)->show();
        return false;
    }

    auto em = ui->m_editorLayer->m_levelSettings->m_effectManager;
    std::set<int> channels;

    // Tymczasowo zamieniamy "domyslny kolor" na konkretny numer kanalu,
    // zeby w zapisanym stringu kazdy obiekt mial wpisany swoj kanal.
    struct Restore { GJSpriteColor* c; int old; };
    std::vector<Restore> restore;

    for (auto obj : CCArrayExt<GameObject*>(selected)) {
        for (auto c : { obj->m_baseColor, obj->m_detailColor }) {
            if (!c) continue;
            int id = effectiveChannel(c);
            if (!isSavableChannel(id)) continue;
            channels.insert(id);
            if (c->m_colorID == 0) {
                restore.push_back({ c, c->m_colorID });
                c->m_colorID = id;
            }
        }
    }

    std::string objectString = ui->copyObjects(selected, false, false);

    for (auto& r : restore) r.c->m_colorID = r.old;

    // Zapisujemy definicje kanalow (+ kanaly, z ktorych one kopiuja kolor)
    std::vector<int> queue(channels.begin(), channels.end());
    std::vector<matjson::Value> colors;
    std::set<int> done;
    while (!queue.empty()) {
        int id = queue.back();
        queue.pop_back();
        if (done.count(id)) continue;
        done.insert(id);

        auto action = em->getColorAction(id);
        if (!action) continue;
        std::string data = colorActionToString(action, id);

        auto m = parseColorString(data);
        if (m.count("9")) {
            int copyId = toInt(m["9"]);
            if (isSavableChannel(copyId) && !done.count(copyId)) queue.push_back(copyId);
        }
        colors.push_back(matjson::makeObject({
            { "id", id },
            { "data", data },
        }));
    }

    std::string name = uniqueName(sanitizeName(rawName));
    auto root = matjson::makeObject({
        { "name", name },
        { "count", static_cast<int>(selected->count()) },
        { "objects", objectString },
        { "colors", matjson::Value(colors) },
    });

    auto path = structuresDir() / (name + ".json");
    auto res = geode::utils::file::writeString(path, root.dump());
    if (!res) {
        Notification::create("Nie udalo sie zapisac :(", NotificationIcon::Error)->show();
        return false;
    }
    Notification::create(
        fmt::format("Dodano \"{}\" do biblioteki", name),
        NotificationIcon::Success
    )->show();
    return true;
}

// Informacje o budowli do wyswietlenia w bibliotece
struct StructureInfo {
    std::filesystem::path path;
    std::string name;
    int objects = 0;
    int colors = 0;
    std::string objectString;
    std::map<int, ccColor3B> colorMap; // zapisane kolory kanalow (do podgladu)
};

StructureInfo readInfo(std::filesystem::path const& path) {
    StructureInfo info;
    info.path = path;
    info.name = path.stem().string();
    auto content = geode::utils::file::readString(path);
    if (!content) return info;
    auto parsed = matjson::parse(content.unwrap());
    if (!parsed) return info;
    auto root = parsed.unwrap();
    info.objects = static_cast<int>(root["count"].asInt().unwrapOr(0));
    if (info.objects == 0) {
        auto objs = root["objects"].asString().unwrapOr("");
        info.objects = static_cast<int>(std::count(objs.begin(), objs.end(), ';'));
    }
    info.objectString = root["objects"].asString().unwrapOr("");

    std::map<int, std::map<std::string, std::string>> raw;
    if (root["colors"].isArray()) {
        for (auto const& c : root["colors"]) {
            info.colors++;
            int id = static_cast<int>(c["id"].asInt().unwrapOr(0));
            raw[id] = parseColorString(c["data"].asString().unwrapOr(""));
        }
    }
    for (auto& [id, m] : raw) {
        // jesli kanal kopiuje kolor innego kanalu, bierzemy tamten
        auto* cur = &m;
        for (int depth = 0; depth < 10; depth++) {
            int copyId = cur->count("9") ? toInt((*cur)["9"]) : 0;
            auto it = raw.find(copyId);
            if (copyId == 0 || it == raw.end()) break;
            cur = &it->second;
        }
        info.colorMap[id] = ccColor3B{
            static_cast<GLubyte>(toInt((*cur)["1"])),
            static_cast<GLubyte>(toInt((*cur)["2"])),
            static_cast<GLubyte>(toInt((*cur)["3"])),
        };
    }
    return info;
}

bool renameStructure(std::filesystem::path const& path, std::string const& rawName) {
    std::string name = sanitizeName(rawName);
    if (name == path.stem().string()) return true;
    name = uniqueName(name);
    auto newPath = structuresDir() / (name + ".json");

    auto content = geode::utils::file::readString(path);
    if (!content) return false;
    auto parsed = matjson::parse(content.unwrap());
    if (!parsed) return false;
    auto root = parsed.unwrap();
    root["name"] = name;
    if (!geode::utils::file::writeString(newPath, root.dump())) return false;
    std::error_code ec;
    std::filesystem::remove(path, ec);
    return true;
}

// ------------------------------------------------------------
//  WKLEJANIE
// ------------------------------------------------------------
void pasteStructure(EditorUI* ui, std::filesystem::path const& path) {
    auto content = geode::utils::file::readString(path);
    if (!content) {
        Notification::create("Nie mozna odczytac pliku", NotificationIcon::Error)->show();
        return;
    }
    auto parsed = matjson::parse(content.unwrap());
    if (!parsed) {
        Notification::create("Uszkodzony plik budowli", NotificationIcon::Error)->show();
        return;
    }
    auto root = parsed.unwrap();
    std::string objectString = root["objects"].asString().unwrapOr("");
    if (objectString.empty()) return;

    auto lel = ui->m_editorLayer;
    auto em = lel->m_levelSettings->m_effectManager;

    // Kazdy zapisany kanal dostaje WOLNY numer w tym poziomie,
    // zeby nie zepsuc kolorow, ktore juz tu sa.
    auto used = usedChannelsInLevel(lel);
    std::map<int, int> remap;
    std::vector<std::pair<int, std::string>> savedColors;
    int next = 1;

    if (root["colors"].isArray()) {
        for (auto const& c : root["colors"]) {
            int id = static_cast<int>(c["id"].asInt().unwrapOr(0));
            std::string data = c["data"].asString().unwrapOr("");
            if (id == 0) continue;
            while (next <= 999 && used.count(next)) next++;
            if (next > 999) {
                Notification::create("Brak wolnych kanalow kolorow!", NotificationIcon::Error)->show();
                return;
            }
            remap[id] = next;
            used.insert(next);
            savedColors.push_back({ id, data });
        }
    }

    // Ustawiamy kolory w nowych kanalach
    for (auto const& [oldId, data] : savedColors) {
        int newId = remap[oldId];
        auto m = parseColorString(data);
        m["6"] = std::to_string(newId);
        if (m.count("9")) {
            auto it = remap.find(toInt(m["9"]));
            if (it != remap.end()) m["9"] = std::to_string(it->second);
        }
        gd::map<gd::string, gd::string> gm;
        for (auto const& [k, v] : m) gm[gd::string(k)] = gd::string(v);

        if (auto action = em->getColorAction(newId)) {
            action->setupFromMap(gm);
        }
    }

    // Wklejamy obiekty z poprawionymi numerami kanalow
    std::string remapped = remapObjectString(objectString, remap);
    auto pasted = ui->pasteObjects(gd::string(remapped), false, false);
    if (!pasted || pasted->count() == 0) {
        Notification::create("Nic nie wklejono", NotificationIcon::Warning)->show();
        return;
    }

    // Przesuwamy budowle na srodek ekranu (z zachowaniem siatki 30x30)
    CCPoint minP{ 1e9f, 1e9f }, maxP{ -1e9f, -1e9f };
    for (auto obj : CCArrayExt<GameObject*>(pasted)) {
        auto p = obj->getPosition();
        minP.x = std::min(minP.x, p.x); minP.y = std::min(minP.y, p.y);
        maxP.x = std::max(maxP.x, p.x); maxP.y = std::max(maxP.y, p.y);
    }
    CCPoint center{ (minP.x + maxP.x) / 2.f, (minP.y + maxP.y) / 2.f };
    auto win = CCDirector::get()->getWinSize();
    auto target = lel->m_objectLayer->convertToNodeSpace(ccp(win.width / 2.f, win.height / 2.f));
    CCPoint offset{
        std::round((target.x - center.x) / 30.f) * 30.f,
        std::round((target.y - center.y) / 30.f) * 30.f,
    };
    for (auto obj : CCArrayExt<GameObject*>(pasted)) {
        ui->moveObject(obj, offset);
    }
    ui->updateButtons();

    Notification::create(
        fmt::format("Wklejono {} obiektow", pasted->count()),
        NotificationIcon::Success
    )->show();
}

} // namespace ss


// ------------------------------------------------------------
//  Wspolna baza okienek
// ------------------------------------------------------------
class SSBaseLayer : public FLAlertLayer {
protected:
    CCSize m_size;
    CCPoint m_center;

    bool initBase(CCSize size, char const* title) {
        if (!this->initWithColor({ 0, 0, 0, 150 })) return false;
        m_size = size;
        auto win = CCDirector::get()->getWinSize();
        m_center = ccp(win.width / 2, win.height / 2);

        m_mainLayer = CCLayer::create();
        this->addChild(m_mainLayer);

        auto bg = CCScale9Sprite::create("GJ_square01.png", { 0, 0, 80, 80 });
        bg->setContentSize(size);
        bg->setPosition(m_center);
        m_mainLayer->addChild(bg);

        auto label = CCLabelBMFont::create(title, "goldFont.fnt");
        label->setScale(.8f);
        label->setPosition(m_center + ccp(0, size.height / 2 - 20));
        m_mainLayer->addChild(label);

        m_buttonMenu = CCMenu::create();
        m_buttonMenu->setPosition(ccp(0, 0));
        m_mainLayer->addChild(m_buttonMenu);

        auto closeBtn = CCMenuItemSpriteExtra::create(
            CCSprite::createWithSpriteFrameName("GJ_closeBtn_001.png"),
            this, menu_selector(SSBaseLayer::onClose)
        );
        closeBtn->setPosition(m_center + ccp(-size.width / 2 + 5, size.height / 2 - 5));
        closeBtn->setScale(.8f);
        m_buttonMenu->addChild(closeBtn);

        this->setTouchEnabled(true);
        this->setKeypadEnabled(true);
        return true;
    }

public:
    void onClose(CCObject*) {
        this->setKeypadEnabled(false);
        this->setTouchEnabled(false);
        this->removeFromParentAndCleanup(true);
    }
    void keyBackClicked() override { this->onClose(nullptr); }
};

// ------------------------------------------------------------
//  Okienko z polem na nazwe (dodawanie / zmiana nazwy)
// ------------------------------------------------------------
class NameInputLayer : public SSBaseLayer {
    TextInput* m_input = nullptr;
    std::function<void(std::string)> m_callback;

    bool init(char const* title, std::string const& start, std::function<void(std::string)> cb) {
        if (!this->initBase({ 300, 150 }, title)) return false;
        m_callback = std::move(cb);

        m_input = TextInput::create(240, "Nazwa budowli");
        m_input->setCommonFilter(CommonFilter::Any);
        m_input->setMaxCharCount(40);
        m_input->setString(start);
        m_input->setPosition(m_center + ccp(0, 5));
        m_mainLayer->addChild(m_input);

        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("OK"), this, menu_selector(NameInputLayer::onOK)
        );
        btn->setPosition(m_center + ccp(0, -45));
        m_buttonMenu->addChild(btn);

        handleTouchPriority(this);
        return true;
    }

    void onOK(CCObject*) {
        std::string name = m_input->getString();
        if (name.empty()) {
            Notification::create("Wpisz nazwe!", NotificationIcon::Warning)->show();
            return;
        }
        auto cb = m_callback;
        this->onClose(nullptr);
        if (cb) cb(name);
    }

public:
    static NameInputLayer* create(char const* title, std::string const& start, std::function<void(std::string)> cb) {
        auto ret = new NameInputLayer();
        if (ret->init(title, start, std::move(cb))) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }
};

// ------------------------------------------------------------
//  BIBLIOTEKA BUDOWLI
// ------------------------------------------------------------
class LibraryLayer : public SSBaseLayer {
    EditorUI* m_ui = nullptr;
    ScrollLayer* m_list = nullptr;
    CCLabelBMFont* m_countLabel = nullptr;
    std::vector<ss::StructureInfo> m_items;

    static constexpr float LIST_W = 360.f;
    static constexpr float LIST_H = 190.f;
    static constexpr float ROW_H = 40.f;

    bool init(EditorUI* ui) {
        if (!this->initBase({ 400, 290 }, "Biblioteka budowli")) return false;
        m_ui = ui;

        // tlo listy
        auto listBg = CCScale9Sprite::create("square02b_001.png", { 0, 0, 80, 80 });
        listBg->setColor({ 0, 0, 0 });
        listBg->setOpacity(80);
        listBg->setContentSize({ LIST_W + 6, LIST_H + 6 });
        listBg->setPosition(m_center + ccp(0, -5));
        m_mainLayer->addChild(listBg);

        m_list = ScrollLayer::create({ LIST_W, LIST_H });
        m_list->setPosition(m_center + ccp(-LIST_W / 2, -5 - LIST_H / 2));
        m_mainLayer->addChild(m_list);

        // przycisk "+ Dodaj zaznaczone"
        auto addSpr = ButtonSprite::create("+ Dodaj zaznaczone", "bigFont.fnt", "GJ_button_01.png", .8f);
        addSpr->setScale(.55f);
        auto addBtn = CCMenuItemSpriteExtra::create(addSpr, this, menu_selector(LibraryLayer::onAdd));
        addBtn->setPosition(m_center + ccp(60, -m_size.height / 2 + 22));
        m_buttonMenu->addChild(addBtn);

        m_countLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_countLabel->setScale(.5f);
        m_countLabel->setPosition(m_center + ccp(-120, -m_size.height / 2 + 22));
        m_mainLayer->addChild(m_countLabel);

        this->refresh();
        return true;
    }

    // Rysuje budowle tak jak GD rysuje podglad w Custom Objects,
    // a potem koloruje obiekty zapisanymi kolorami.
    CCNode* makePreview(ss::StructureInfo const& info) {
        if (info.objectString.empty()) return nullptr;
        auto objects = CCArray::create();
        auto sprite = m_ui->spriteFromObjectString(
            gd::string(info.objectString), false, false, 1000, objects, nullptr, nullptr
        );
        if (!sprite) return nullptr;

        for (auto obj : CCArrayExt<GameObject*>(objects)) {
            auto base = info.colorMap.find(ss::effectiveChannel(obj->m_baseColor));
            if (base != info.colorMap.end()) obj->updateMainColor(base->second);
            if (obj->m_detailColor) {
                auto detail = info.colorMap.find(ss::effectiveChannel(obj->m_detailColor));
                if (detail != info.colorMap.end()) obj->updateSecondaryColor(detail->second);
            }
        }
        return sprite;
    }

    CCNode* makeRow(int idx, ss::StructureInfo const& info) {
        auto row = CCNode::create();
        row->setContentSize({ LIST_W, ROW_H });
        row->setAnchorPoint({ 0, 0 });

        auto bg = CCScale9Sprite::create("square02b_001.png", { 0, 0, 80, 80 });
        bg->setColor(idx % 2 ? ccColor3B{ 161, 88, 44 } : ccColor3B{ 194, 114, 62 });
        bg->setContentSize({ LIST_W - 4, ROW_H - 4 });
        bg->setPosition(ccp(LIST_W / 2, ROW_H / 2));
        row->addChild(bg);

        // podglad budowli
        constexpr float PREVIEW = 32.f;
        if (auto preview = this->makePreview(info)) {
            auto size = preview->getContentSize();
            float sc = std::min({ PREVIEW / std::max(size.width, 1.f), PREVIEW / std::max(size.height, 1.f), 1.5f });
            preview->setScale(sc);
            preview->setPosition(ccp(8 + PREVIEW / 2, ROW_H / 2));
            row->addChild(preview);
        }

        std::string name = info.name;
        if (name.size() > 22) name = name.substr(0, 21) + "...";
        auto nameLbl = CCLabelBMFont::create(name.c_str(), "bigFont.fnt");
        nameLbl->setAnchorPoint({ 0, .5f });
        nameLbl->limitLabelWidth(135, .45f, .1f);
        nameLbl->setPosition(ccp(48, ROW_H / 2 + 6));
        row->addChild(nameLbl);

        auto infoLbl = CCLabelBMFont::create(
            fmt::format("{} obiektow, {} kolorow", info.objects, info.colors).c_str(), "chatFont.fnt"
        );
        infoLbl->setAnchorPoint({ 0, .5f });
        infoLbl->setScale(.55f);
        infoLbl->setPosition(ccp(48, ROW_H / 2 - 9));
        row->addChild(infoLbl);

        auto menu = CCMenu::create();
        menu->setPosition(ccp(0, 0));
        menu->setContentSize(row->getContentSize());
        row->addChild(menu);

        auto addButton = [&](char const* text, char const* tex, SEL_MenuHandler sel, float x, float w) {
            auto spr = ButtonSprite::create(text, w, true, "bigFont.fnt", tex, 25, .5f);
            spr->setScale(.7f);
            auto btn = CCMenuItemSpriteExtra::create(spr, this, sel);
            btn->setTag(idx);
            btn->setPosition(ccp(x, ROW_H / 2));
            menu->addChild(btn);
        };
        addButton("Wstaw", "GJ_button_01.png", menu_selector(LibraryLayer::onInsert), LIST_W - 120, 60);
        addButton("Nazwa", "GJ_button_04.png", menu_selector(LibraryLayer::onRename), LIST_W - 62, 50);
        addButton("X", "GJ_button_06.png", menu_selector(LibraryLayer::onDelete), LIST_W - 20, 15);
        return row;
    }

    void refresh() {
        m_items.clear();
        for (auto const& p : ss::listStructures()) m_items.push_back(ss::readInfo(p));
        m_countLabel->setString(fmt::format("Budowli: {}", m_items.size()).c_str());

        auto content = m_list->m_contentLayer;
        content->removeAllChildren();

        float totalH = std::max(LIST_H, ROW_H * m_items.size());
        content->setContentSize({ LIST_W, totalH });

        if (m_items.empty()) {
            auto lbl = CCLabelBMFont::create(
                "Pusto! Zaznacz budowle i kliknij\n\"+ Dodaj zaznaczone\"", "bigFont.fnt"
            );
            lbl->setAlignment(kCCTextAlignmentCenter);
            lbl->setScale(.4f);
            lbl->setPosition(ccp(LIST_W / 2, totalH / 2));
            content->addChild(lbl);
        }

        for (size_t i = 0; i < m_items.size(); i++) {
            auto row = this->makeRow(static_cast<int>(i), m_items[i]);
            row->setPosition(ccp(0, totalH - ROW_H * (i + 1)));
            content->addChild(row);
        }

        m_list->scrollToTop();
        handleTouchPriority(this, true);
    }

    ss::StructureInfo const* itemFrom(CCObject* sender) {
        int idx = static_cast<CCNode*>(sender)->getTag();
        if (idx < 0 || idx >= int(m_items.size())) return nullptr;
        return &m_items[idx];
    }

    void onAdd(CCObject*) {
        auto sel = m_ui->getSelectedObjects();
        if (!sel || sel->count() == 0) {
            Notification::create("Najpierw zaznacz budowle w edytorze!", NotificationIcon::Warning)->show();
            return;
        }
        Ref<LibraryLayer> self = this;
        if (auto l = NameInputLayer::create("Nowa budowla", "", [self](std::string name) {
            if (ss::saveSelection(self->m_ui, name)) self->refresh();
        })) l->show();
    }

    void onInsert(CCObject* sender) {
        auto item = this->itemFrom(sender);
        if (!item) return;
        auto path = item->path;
        auto ui = m_ui;
        this->onClose(nullptr);
        ss::pasteStructure(ui, path);
    }

    void onRename(CCObject* sender) {
        auto item = this->itemFrom(sender);
        if (!item) return;
        auto path = item->path;
        Ref<LibraryLayer> self = this;
        if (auto l = NameInputLayer::create("Zmien nazwe", item->name, [self, path](std::string name) {
            if (!ss::renameStructure(path, name)) {
                Notification::create("Nie udalo sie zmienic nazwy", NotificationIcon::Error)->show();
            }
            self->refresh();
        })) l->show();
    }

    void onDelete(CCObject* sender) {
        auto item = this->itemFrom(sender);
        if (!item) return;
        auto path = item->path;
        Ref<LibraryLayer> self = this;
        geode::createQuickPopup(
            "Usun budowle",
            fmt::format("Na pewno usunac <cy>{}</c> z biblioteki?", item->name),
            "Nie", "Usun",
            [self, path](auto, bool yes) {
                if (!yes) return;
                std::error_code ec;
                std::filesystem::remove(path, ec);
                self->refresh();
            }
        );
    }

public:
    static LibraryLayer* create(EditorUI* ui) {
        auto ret = new LibraryLayer();
        if (ret->init(ui)) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }
};

// ------------------------------------------------------------
//  Przycisk "Biblioteka" w edytorze
// ------------------------------------------------------------
class $modify(SSEditorUI, EditorUI) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorUI::init(lel)) return false;

        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("structure-saver-menu"_spr);

        auto spr = ButtonSprite::create("Biblioteka", "bigFont.fnt", "GJ_button_02.png", .8f);
        spr->setScale(.5f);
        auto btn = CCMenuItemSpriteExtra::create(spr, this, menu_selector(SSEditorUI::onSSLibrary));
        btn->setID("library-button"_spr);
        menu->addChild(btn);

        menu->setPosition(ccp(win.width / 2, win.height - 50));
        this->addChild(menu, 10);
        return true;
    }

    void onSSLibrary(CCObject*) {
        if (auto layer = LibraryLayer::create(this)) layer->show();
    }
};
