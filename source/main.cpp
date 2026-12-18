// kaiHEN Tools: start, stop and restart kaiHEN's plugins from Ultrahand (Switch 2).
//
//   USB:      MTP (sys-haze) on/off
//   Plugins:  every folder in sdmc:/kaihen/plugins: A turns it on or off, Y restarts it.
//             ovll (the overlay loader this overlay runs in) can only be restarted.
//   kaiHEN:   restart every plugin (what a hot reboot does for plugins, e.g. after an update).
//
// The overlay runs inside nx-ovlloader, a kaiHEN plugin. HEN refuses a hot reload (new HEN/RO)
// from a plugin, since the reload ends every plugin, so that stays with the hot-reboot app in the
// homebrew menu. Plugin actions (henRunPluginAction) are allowed.

#define TESLA_INIT_IMPL
#include <ultra.hpp>
#include <tesla.hpp>
#include <kaihen.h>

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr const char* kPluginDir = "sdmc:/kaihen/plugins";
constexpr const char* kLoader = "ovll";      // this overlay's own host
constexpr const char* kMtp = "sys-haze";

// Plugins that hook into FS / game launches when the console starts: restarted while it runs
// they did not hook in again (2026-12-18: seedswap-sig restarted -> every SeedSwap game crashed
// at launch until a cold boot). They are left alone here.
bool bootOnly(const std::string& n) { return n == "seedswap-sig"; }

// ---------------------------------------------------------------- HEN

Service g_hen{};
bool g_henOpen = false;
Result g_henRc = 0;

bool henOpen() {
    if (g_henOpen) return true;
    Service ro{};
    g_henRc = kaihenGetRoSession(&ro);   // borrowed, not closed
    if (R_SUCCEEDED(g_henRc)) g_henRc = kaihenOpenHomebrewSession(&ro, &g_hen);
    g_henOpen = R_SUCCEEDED(g_henRc);
    return g_henOpen;
}

void henClose() {
    if (g_henOpen) serviceClose(&g_hen);
    g_henOpen = false;
}

HenPluginName makeName(const std::string& n) {
    HenPluginName name{};
    std::strncpy(name.name, n.c_str(), sizeof(name.name) - 1);
    return name;
}

enum class PState { Off, On, Unknown, Closing, Error };

PState pluginState(const std::string& n) {
    if (!henOpen()) return PState::Error;
    const HenPluginName name = makeName(n);
    HenPluginProcess p{};
    if (R_FAILED(henGetPluginProcess(&g_hen, &name, &p))) return PState::Error;
    switch (p.state) {
        case HenPluginState_Running: return PState::On;
        case HenPluginState_Stopped: return PState::Off;
        case HenPluginState_Closing: return PState::Closing;
        default: return PState::Unknown;
    }
}

const char* stateText(PState s) {
    switch (s) {
        case PState::On: return "läuft";
        case PState::Off: return "aus";
        case PState::Closing: return "beendet...";
        case PState::Unknown: return "unbekannt";
        default: return "-";
    }
}

const char* actionName(HenPluginAction a) {
    switch (a) {
        case HenPluginAction_Start: return "gestartet";
        case HenPluginAction_Stop: return "gestoppt";
        default: return "neu gestartet";
    }
}

/// Runs a plugin action and waits for it (up to 10 s). The text says how it went.
bool runAction(const std::string& n, HenPluginAction action, std::string& text) {
    if (!henOpen()) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "kein kaiHEN (0x%X)", g_henRc);
        text = buf;
        return false;
    }
    const HenPluginName name = makeName(n);
    Result rc = henRunPluginAction(&g_hen, &name, action);
    if (R_FAILED(rc)) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s: abgelehnt (0x%X)", n.c_str(), rc);
        text = buf;
        return false;
    }
    HenPluginActionStatus st{};
    for (int i = 0; i < 100; i++) {
        svcSleepThread(100'000'000);
        if (R_FAILED(henGetPluginActionStatus(&g_hen, &st))) break;
        if (st.phase == HenPluginActionPhase_Finished) break;
    }
    if (st.phase == HenPluginActionPhase_Waiting) {
        text = n + ": wartet auf den Spielstart";
        return true;
    }
    if (st.phase != HenPluginActionPhase_Finished) {
        text = n + ": läuft noch...";
        return true;
    }
    if (R_FAILED(st.result)) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s: Fehler 0x%X (Schritt %u)", n.c_str(), st.result, st.stage);
        text = buf;
        return false;
    }
    text = n + " " + actionName(action);
    return true;
}

void notify(const std::string& text) {
    if (tsl::notification) tsl::notification->showNow(text, 22);
}

// ---------------------------------------------------------------- plugins on the SD card

std::vector<std::string> listPlugins() {
    std::vector<std::string> out;
    DIR* d = opendir(kPluginDir);
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string n = e->d_name;
        std::string nso = std::string(kPluginDir) + "/" + n + "/" + n + ".nso";
        struct stat st;
        if (stat(nso.c_str(), &st) == 0) {
            out.push_back(n);
            continue;
        }
        // the older flat layout: plugins/<name>.nso
        if (n.size() > 4 && n.compare(n.size() - 4, 4, ".nso") == 0) out.push_back(n.substr(0, n.size() - 4));
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

// ---------------------------------------------------------------- UI

struct Row {
    std::string name;
    tsl::elm::ListItem* item = nullptr;
};

class ToolsGui : public tsl::Gui {
    std::vector<Row> m_rows;
    tsl::elm::ToggleListItem* m_mtp = nullptr;
    bool m_hasMtp = false;
    u64 m_nextRefresh = 0;

    void refreshStates() {
        for (auto& r : m_rows) {
            const PState s = pluginState(r.name);
            r.item->setValue(stateText(s), s != PState::On);
        }
        if (m_mtp) {
            const PState s = pluginState(kMtp);
            if ((s == PState::On) != m_mtp->getState()) m_mtp->setState(s == PState::On);
        }
    }

public:
    tsl::elm::Element* createUI() override {
        auto* frame = new tsl::elm::OverlayFrame("kaiHEN Tools", APP_VERSION);
        auto* list = new tsl::elm::List();
        const std::vector<std::string> plugins = listPlugins();

        for (const auto& n : plugins)
            if (n == kMtp) m_hasMtp = true;

        list->addItem(new tsl::elm::CategoryHeader("USB"));
        if (m_hasMtp) {
            m_mtp = new tsl::elm::ToggleListItem("MTP (sys-haze)", pluginState(kMtp) == PState::On);
            m_mtp->setStateChangedListener([this](bool on) {
                std::string text;
                runAction(kMtp, on ? HenPluginAction_Start : HenPluginAction_Stop, text);
                notify(std::string("MTP ") + (on ? "an: " : "aus: ") + text);
                m_nextRefresh = 0;
            });
            list->addItem(m_mtp);
        } else {
            list->addItem(new tsl::elm::ListItem("sys-haze nicht installiert", "", true));
        }

        list->addItem(new tsl::elm::CategoryHeader("Plugins  \uE0E0 an/aus  \uE0E3 neu starten"));
        for (const auto& n : plugins) {
            auto* item = new tsl::elm::ListItem(n == kLoader ? n + " (Overlay-Loader)"
                                              : bootOnly(n) ? n + " (nur beim Boot)" : n, "");
            m_rows.push_back({n, item});
            item->setClickListener([this, n](u64 keys) {
                const bool restart = keys & KEY_Y;
                if (!(keys & KEY_A) && !restart) return false;
                std::string text;
                if (bootOnly(n)) {
                    notify(n + ": nur beim Boot (Neustart im Betrieb laesst Spiele crashen)");
                    return true;
                }
                if (n == kLoader) {
                    // ends this overlay: kaiHEN starts the loader again
                    if (!restart && !(keys & KEY_A)) return false;
                    notify("Overlay-Loader wird neu gestartet");
                    runAction(n, HenPluginAction_Restart, text);
                    return true;
                }
                const bool on = pluginState(n) == PState::On;
                const HenPluginAction a = restart ? HenPluginAction_Restart
                                        : on      ? HenPluginAction_Stop
                                                  : HenPluginAction_Start;
                runAction(n, a, text);
                notify(text);
                m_nextRefresh = 0;
                return true;
            });
            list->addItem(item);
        }

        list->addItem(new tsl::elm::CategoryHeader("kaiHEN"));
        auto* all = new tsl::elm::ListItem("Alle Plugins neu starten", "\uE0E0");
        all->setClickListener([this, plugins](u64 keys) {
            if (!(keys & KEY_A)) return false;
            int ok = 0, failed = 0;
            for (const auto& n : plugins) {
                if (n == kLoader || bootOnly(n) || pluginState(n) != PState::On) continue;
                std::string text;
                (runAction(n, HenPluginAction_Restart, text) ? ok : failed)++;
            }
            char buf[96];
            std::snprintf(buf, sizeof(buf), "%d Plugins neu gestartet%s", ok, failed ? ", Fehler bei einigen" : "");
            notify(buf);
            // last the loader itself: this overlay ends, kaiHEN starts it again
            std::string text;
            runAction(kLoader, HenPluginAction_Restart, text);
            return true;
        });
        list->addItem(all);
        list->addItem(new tsl::elm::ListItem("kaiHEN selbst (Hot Reboot)", "App im hbmenu", true));
        list->addItem(new tsl::elm::ListItem("Danach crashen SeedSwap-Spiele:", "", true));
        list->addItem(new tsl::elm::ListItem("Switch komplett neu starten", "", true));

        frame->setContent(list);
        return frame;
    }

    void update() override {
        const u64 now = armTicksToNs(armGetSystemTick()) / 1'000'000ull;
        if (now < m_nextRefresh) return;
        m_nextRefresh = now + 1000;
        refreshStates();
    }
};

class ToolsOverlay : public tsl::Overlay {
public:
    void initServices() override {}
    void exitServices() override { henClose(); }
    std::unique_ptr<tsl::Gui> loadInitialGui() override { return initially<ToolsGui>(); }
};

}  // namespace

int main(int argc, char** argv) {
    return tsl::loop<ToolsOverlay>(argc, argv);
}
