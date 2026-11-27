// Structure Saver - mod do Geometry Dash (Geode)
// Zapisuje zaznaczone obiekty razem z kolorami kanalow (bez BG i Ground)
// i pozwala wkleic je do innego poziomu.

#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/ui/TextInput.hpp>
#include <Geode/utils/file.hpp>
#include <matjson.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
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
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ' ') out += c;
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
void saveSelection(EditorUI* ui, std::string const& rawName) {
    auto selected = ui->getSelectedObjects();
    if (!selected || selected->count() == 0) {
        Notification::create("Najpierw zaznacz jakies obiekty!", NotificationIcon::Warning)->show();
        return;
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

    std::string name = sanitizeName(rawName);
    auto root = matjson::makeObject({
        { "name", name },
        { "objects", objectString },
        { "colors", matjson::Value(colors) },
    });

    auto path = structuresDir() / (name + ".json");
    auto res = geode::utils::file::writeString(path, root.dump());
    if (!res) {
        Notification::create("Nie udalo sie zapisac :(", NotificationIcon::Error)->show();
        return;
    }
    Notification::create(
        fmt::format("Zapisano \"{}\" ({} obiektow, {} kolorow)", name, selected->count(), colors.size()),
        NotificationIcon::Success
    )->show();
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
    EditorUI* m_ui = nullptr;
    CCSize m_size;

    bool initBase(EditorUI* ui, CCSize size, char const* title) {
        if (!this->initWithColor({ 0, 0, 0, 150 })) return false;
        m_ui = ui;
        m_size = size;
        auto win = CCDirector::get()->getWinSize();

        m_mainLayer = CCLayer::create();
        this->addChild(m_mainLayer);

        auto bg = CCScale9Sprite::create("GJ_square01.png", { 0, 0, 80, 80 });
        bg->setContentSize(size);
        bg->setPosition(ccp(win.width / 2, win.height / 2));
        m_mainLayer->addChild(bg);

        auto label = CCLabelBMFont::create(title, "goldFont.fnt");
        label->setScale(.8f);
        label->setPosition(ccp(win.width / 2, win.height / 2 + size.height / 2 - 20));
        m_mainLayer->addChild(label);

        m_buttonMenu = CCMenu::create();
        m_buttonMenu->setPosition(ccp(0, 0));
        m_mainLayer->addChild(m_buttonMenu);

        auto closeBtn = CCMenuItemSpriteExtra::create(
            CCSprite::createWithSpriteFrameName("GJ_closeBtn_001.png"),
            this, menu_selector(SSBaseLayer::onClose)
        );
        closeBtn->setPosition(ccp(win.width / 2 - size.width / 2 + 5, win.height / 2 + size.height / 2 - 5));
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
//  Okienko "Zapisz budowle"
// ------------------------------------------------------------
class SaveStructureLayer : public SSBaseLayer {
    TextInput* m_input = nullptr;

    bool init(EditorUI* ui) {
        if (!this->initBase(ui, { 300, 150 }, "Zapisz budowle")) return false;
        auto win = CCDirector::get()->getWinSize();

        m_input = TextInput::create(240, "Nazwa budowli");
        m_input->setCommonFilter(CommonFilter::Any);
        m_input->setMaxCharCount(40);
        m_input->setPosition(ccp(win.width / 2, win.height / 2 + 5));
        m_mainLayer->addChild(m_input);

        auto btn = CCMenuItemSpriteExtra::create(
            ButtonSprite::create("Zapisz"), this, menu_selector(SaveStructureLayer::onSave)
        );
        btn->setPosition(ccp(win.width / 2, win.height / 2 - 45));
        m_buttonMenu->addChild(btn);

        handleTouchPriority(this);
        return true;
    }

    void onSave(CCObject*) {
        std::string name = m_input->getString();
        if (name.empty()) {
            Notification::create("Wpisz nazwe!", NotificationIcon::Warning)->show();
            return;
        }
        ss::saveSelection(m_ui, name);
        this->onClose(nullptr);
    }

public:
    static SaveStructureLayer* create(EditorUI* ui) {
        auto ret = new SaveStructureLayer();
        if (ret->init(ui)) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }
};

// ------------------------------------------------------------
//  Okienko "Wklej budowle" (lista zapisanych)
// ------------------------------------------------------------
class LoadStructureLayer : public SSBaseLayer {
    static constexpr int PER_PAGE = 5;
    std::vector<std::filesystem::path> m_files;
    int m_page = 0;
    CCMenu* m_listMenu = nullptr;
    CCLabelBMFont* m_pageLabel = nullptr;

    bool init(EditorUI* ui) {
        if (!this->initBase(ui, { 340, 250 }, "Wklej budowle")) return false;
        auto win = CCDirector::get()->getWinSize();

        m_listMenu = CCMenu::create();
        m_listMenu->setPosition(ccp(0, 0));
        m_mainLayer->addChild(m_listMenu);

        auto prev = CCMenuItemSpriteExtra::create(
            CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png"),
            this, menu_selector(LoadStructureLayer::onPrev)
        );
        prev->setScale(.6f);
        prev->setPosition(ccp(win.width / 2 - 140, win.height / 2 - 10));
        m_buttonMenu->addChild(prev);

        auto nextSpr = CCSprite::createWithSpriteFrameName("GJ_arrow_01_001.png");
        nextSpr->setFlipX(true);
        auto next = CCMenuItemSpriteExtra::create(nextSpr, this, menu_selector(LoadStructureLayer::onNext));
        next->setScale(.6f);
        next->setPosition(ccp(win.width / 2 + 140, win.height / 2 - 10));
        m_buttonMenu->addChild(next);

        m_pageLabel = CCLabelBMFont::create("", "goldFont.fnt");
        m_pageLabel->setScale(.5f);
        m_pageLabel->setPosition(ccp(win.width / 2, win.height / 2 - 110));
        m_mainLayer->addChild(m_pageLabel);

        this->refresh();
        handleTouchPriority(this);
        return true;
    }

    void refresh() {
        m_files = ss::listStructures();
        int pages = std::max(1, (int(m_files.size()) + PER_PAGE - 1) / PER_PAGE);
        m_page = std::clamp(m_page, 0, pages - 1);
        m_pageLabel->setString(fmt::format("Strona {}/{}", m_page + 1, pages).c_str());

        m_listMenu->removeAllChildren();
        auto win = CCDirector::get()->getWinSize();

        if (m_files.empty()) {
            auto lbl = CCLabelBMFont::create("Brak zapisanych budowli", "bigFont.fnt");
            lbl->setScale(.45f);
            lbl->setPosition(ccp(win.width / 2, win.height / 2));
            m_listMenu->addChild(lbl);
            return;
        }

        float top = win.height / 2 + 65;
        for (int i = 0; i < PER_PAGE; i++) {
            int idx = m_page * PER_PAGE + i;
            if (idx >= int(m_files.size())) break;
            float y = top - i * 35;

            std::string name = m_files[idx].stem().string();
            if (name.size() > 18) name = name.substr(0, 17) + "...";

            auto pasteSpr = ButtonSprite::create(name.c_str(), 200, true, "bigFont.fnt", "GJ_button_01.png", 30, .5f);
            auto pasteBtn = CCMenuItemSpriteExtra::create(pasteSpr, this, menu_selector(LoadStructureLayer::onPaste));
            pasteBtn->setTag(idx);
            pasteBtn->setPosition(ccp(win.width / 2 - 20, y));
            m_listMenu->addChild(pasteBtn);

            auto delSpr = ButtonSprite::create("X", 20, true, "bigFont.fnt", "GJ_button_06.png", 30, .5f);
            auto delBtn = CCMenuItemSpriteExtra::create(delSpr, this, menu_selector(LoadStructureLayer::onDelete));
            delBtn->setTag(idx);
            delBtn->setPosition(ccp(win.width / 2 + 110, y));
            m_listMenu->addChild(delBtn);
        }
        handleTouchPriority(this, true);
    }

    void onPrev(CCObject*) { m_page--; this->refresh(); }
    void onNext(CCObject*) { m_page++; this->refresh(); }

    void onPaste(CCObject* sender) {
        int idx = sender->getTag();
        if (idx < 0 || idx >= int(m_files.size())) return;
        auto path = m_files[idx];
        auto ui = m_ui;
        this->onClose(nullptr);
        ss::pasteStructure(ui, path);
    }

    void onDelete(CCObject* sender) {
        int idx = sender->getTag();
        if (idx < 0 || idx >= int(m_files.size())) return;
        auto path = m_files[idx];
        Ref<LoadStructureLayer> self = this;
        geode::createQuickPopup(
            "Usun",
            fmt::format("Na pewno usunac <cy>{}</c>?", path.stem().string()),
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
    static LoadStructureLayer* create(EditorUI* ui) {
        auto ret = new LoadStructureLayer();
        if (ret->init(ui)) { ret->autorelease(); return ret; }
        delete ret;
        return nullptr;
    }
};

// ------------------------------------------------------------
//  Przyciski w edytorze
// ------------------------------------------------------------
class $modify(SSEditorUI, EditorUI) {
    bool init(LevelEditorLayer* lel) {
        if (!EditorUI::init(lel)) return false;

        auto win = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("structure-saver-menu"_spr);

        auto saveSpr = ButtonSprite::create("Zapisz budowle", "bigFont.fnt", "GJ_button_01.png", .8f);
        saveSpr->setScale(.45f);
        auto saveBtn = CCMenuItemSpriteExtra::create(saveSpr, this, menu_selector(SSEditorUI::onSSSave));
        menu->addChild(saveBtn);

        auto loadSpr = ButtonSprite::create("Wklej budowle", "bigFont.fnt", "GJ_button_02.png", .8f);
        loadSpr->setScale(.45f);
        auto loadBtn = CCMenuItemSpriteExtra::create(loadSpr, this, menu_selector(SSEditorUI::onSSLoad));
        menu->addChild(loadBtn);

        menu->alignItemsHorizontallyWithPadding(6.f);
        menu->setPosition(ccp(win.width / 2, win.height - 50));
        this->addChild(menu, 10);
        return true;
    }

    void onSSSave(CCObject*) {
        auto sel = this->getSelectedObjects();
        if (!sel || sel->count() == 0) {
            Notification::create("Najpierw zaznacz budowle!", NotificationIcon::Warning)->show();
            return;
        }
        if (auto layer = SaveStructureLayer::create(this)) layer->show();
    }

    void onSSLoad(CCObject*) {
        if (auto layer = LoadStructureLayer::create(this)) layer->show();
    }
};
