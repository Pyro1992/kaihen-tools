// kaiHEN Tools: start, stop and restart kaiHEN's plugins from Ultrahand (Switch 2).
//
//   USB:      MTP (sys-haze) on/off
//   Plugins:  every folder in sdmc:/kaihen/plugins: A turns it on or off, Y restarts it.
//             nx-ovlloader (formerly ovll), which this overlay runs in, can only be restarted (Y).
//   kaiHEN:   restart every plugin (what a hot reboot does for plugins, e.g. after an update).
//
// The overlay runs inside nx-ovlloader, a kaiHEN plugin. HEN refuses a hot reload (new HEN/RO)
// from a plugin, since the reload ends every plugin, so that stays with the hot-reboot app in the
// homebrew menu. Plugin actions (henRunPluginAction) are allowed.
//
// Everything that talks to HEN runs on a thread of its own: HEN can take a while to answer, and
// the menu must not stand still meanwhile (a press made then lands on the wrong plugin).

#define TESLA_INIT_IMPL
#include <ultra.hpp>
#include <tesla.hpp>
#include <kaihen.h>

#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr const char* kPluginDir = "sdmc:/kaihen/plugins";
// This overlay's own host: stopping it ends every overlay until the next boot. It was renamed.
bool isLoader(const std::string& n) { return n == "nx-ovlloader" || n == "ovll"; }
constexpr const char* kMtp = "sys-haze";

// SeedSwap's signature plugin: restarted while the console runs (plugin restart, kaiHEN hot
// reboot) it has no handle to FS's process, so it cannot patch the signature checks and every
// SeedSwap game crashes at launch (2026-12-18). The SeedSwap app hands it HEN's FS process when it
// opens (SIGCMD_GIVE_FS_PROCESS, SeedSwap source/sigcmd.h); this overlay does the same.
constexpr const char* kSeedSwapSig = "seedswap-sig";
constexpr u32 kSigGetStatus = 0, kSigGiveFsProcess = 2;
constexpr u32 kSigHasFs = 1u << 0;
struct SigStatus { u32 version, flags, found, on, result, reserved; };
// Restarting seedswap-sig itself breaks SeedSwap games until a cold boot, even with FS handed
// over again (2026-12-18, likely FS's code is already patched by the old instance). Never restart it.
bool bootOnly(const std::string& n) { return n == kSeedSwapSig; }

// ---------------------------------------------------------------- HEN

Service g_hen{};
std::atomic<bool> g_quit{false};   // the overlay closes: the worker stops waiting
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
    for (int i = 0; i < 100 && !g_quit; i++) {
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

Mutex g_lock{};   // guards g_notes and g_job

std::vector<std::string> g_notes;   // from the worker, shown by the menu

/// From any thread: the menu shows it with its next picture.
void notify(const std::string& text) {
    mutexLock(&g_lock);
    g_notes.push_back(text);
    mutexUnlock(&g_lock);
}

/// 1: armed now, 0: already had FS, 2: plugin not reachable (not running / not serving yet), -1: failed
int seedswapArm(std::string& text) {
    if (!henOpen()) return -1;
    const HenPluginName name = makeName(kSeedSwapSig);
    Service p{};
    if (R_FAILED(henOpenPlugin(&g_hen, &name, &p))) return 2;   // not running / not serving yet
    SigStatus st{};
    Result rc = serviceDispatchOut(&p, kSigGetStatus, st);
    if (R_SUCCEEDED(rc) && (st.flags & kSigHasFs)) {
        serviceClose(&p);
        return 0;
    }
    Handle fs = INVALID_HANDLE;
    rc = henGetFilesystemProcess(&g_hen, &fs);
    if (R_SUCCEEDED(rc)) rc = serviceDispatch(&p, kSigGiveFsProcess, .in_num_handles = 1, .in_handles = {fs});
    if (fs != INVALID_HANDLE) svcCloseHandle(fs);
    SigStatus after{};
    const bool ok = R_SUCCEEDED(rc) && R_SUCCEEDED(serviceDispatchOut(&p, kSigGetStatus, after)) && (after.flags & kSigHasFs);
    serviceClose(&p);
    char buf[96];
    if (ok) std::snprintf(buf, sizeof(buf), "SeedSwap-Signatur wieder aktiv");
    else std::snprintf(buf, sizeof(buf), "SeedSwap-Signatur: Fehler 0x%X (SeedSwap-App oeffnen)", rc);
    text = buf;
    return ok ? 1 : -1;
}

/// After plugin restarts: wait a moment for seedswap-sig to serve, then hand it FS.
void seedswapArmAfterRestart() {
    std::string text;
    for (int i = 0; i < 60 && !g_quit; i++) {   // up to 15 s for the restarted plugin to serve
        const int r = seedswapArm(text);
        if (r != 2) break;
        svcSleepThread(250'000'000);
    }
    if (g_quit) return;
    if (text.empty()) text = "SeedSwap-Signatur: Plugin antwortet nicht";
    notify(text);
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

// ---------------------------------------------------------------- worker: all of the HEN calls

struct Plugin {
    std::string name;
    std::atomic<PState> state{PState::Unknown};
    std::atomic<bool> known{false};   // asked at least once
};

enum class JobKind { None, Action, RestartAll };
struct Job {
    JobKind kind = JobKind::None;
    size_t index = 0;
    HenPluginAction action{};
};

std::vector<std::unique_ptr<Plugin>> g_plugins;   // fixed while the worker runs
Job g_job;
std::atomic<bool> g_busy{false};   // a job waits or runs
Thread g_worker{};
bool g_workerUp = false;

/// False while another job runs: presses are not queued up.
bool submit(const Job& job) {
    if (!g_workerUp || g_busy.exchange(true)) return false;
    mutexLock(&g_lock);
    g_job = job;
    mutexUnlock(&g_lock);
    return true;
}

void restartAll() {
    int ok = 0, failed = 0;
    std::string loader;
    for (const auto& p : g_plugins) {
        if (g_quit) return;
        if (isLoader(p->name)) {
            if (pluginState(p->name) == PState::On) loader = p->name;
            continue;
        }
        if (bootOnly(p->name) || pluginState(p->name) != PState::On) continue;
        std::string text;
        (runAction(p->name, HenPluginAction_Restart, text) ? ok : failed)++;
    }
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%d Plugins neu gestartet%s", ok, failed ? ", Fehler bei einigen" : "");
    notify(buf);
    seedswapArmAfterRestart();
    if (loader.empty() || g_quit) return;
    // last the loader itself: this overlay ends, kaiHEN starts it again
    std::string text;
    if (!runAction(loader, HenPluginAction_Restart, text)) notify(text);
}

void workerMain(void*) {
    {   // after a kaiHEN hot reboot seedswap-sig has no FS process: opening the overlay fixes it
        std::string text;
        const int r = seedswapArm(text);
        if (r == 1 || r == -1) notify(text);
    }
    u64 next = 0;
    while (!g_quit) {
        mutexLock(&g_lock);
        const Job job = g_job;
        g_job = {};
        mutexUnlock(&g_lock);
        if (job.kind != JobKind::None) {
            if (job.kind == JobKind::RestartAll) {
                restartAll();
            } else {
                Plugin& p = *g_plugins[job.index];
                std::string text;
                runAction(p.name, job.action, text);
                notify(text);
                p.state = pluginState(p.name);
            }
            g_busy = false;
            next = 0;
        }
        const u64 now = armTicksToNs(armGetSystemTick());
        if (now >= next) {
            for (const auto& p : g_plugins) {
                if (g_quit) break;
                p->state = pluginState(p->name);
                p->known = true;
            }
            next = armTicksToNs(armGetSystemTick()) + 1'000'000'000ull;
        }
        svcSleepThread(30'000'000);
    }
}

void workerStart() {
    if (g_workerUp) return;
    g_quit = false;
    if (R_FAILED(threadCreate(&g_worker, workerMain, nullptr, nullptr, 0x8000, 0x3F, -2))) return;
    if (R_FAILED(threadStart(&g_worker))) {
        threadClose(&g_worker);
        return;
    }
    g_workerUp = true;
}

void workerStop() {
    if (!g_workerUp) return;
    g_quit = true;
    threadWaitForExit(&g_worker);
    threadClose(&g_worker);
    g_workerUp = false;
}

// ---------------------------------------------------------------- UI

class ToolsGui : public tsl::Gui {
    struct Row {
        tsl::elm::ListItem* item = nullptr;
        std::string shown;
    };
    std::vector<Row> m_rows;   // as g_plugins
    tsl::elm::ToggleListItem* m_mtp = nullptr;
    size_t m_mtpIndex = 0;
    int m_pending = -1;   // the plugin whose action runs

    /// Hands an action to the worker; the row shows "..." until it is done.
    bool act(size_t index, HenPluginAction action) {
        if (!submit({JobKind::Action, index, action})) {
            notify("Moment, die letzte Aktion läuft noch");
            return false;
        }
        m_pending = static_cast<int>(index);
        return true;
    }

    void showStates() {
        const bool busy = g_busy;
        if (!busy) m_pending = -1;
        for (size_t i = 0; i < m_rows.size(); i++) {
            const Plugin& p = *g_plugins[i];
            const PState s = p.state;
            const std::string text = !p.known || static_cast<int>(i) == m_pending ? "..." : stateText(s);
            if (text == m_rows[i].shown) continue;
            m_rows[i].shown = text;
            m_rows[i].item->setValue(text, s != PState::On);
        }
        if (m_mtp && !busy && g_plugins[m_mtpIndex]->known) {
            const bool on = g_plugins[m_mtpIndex]->state == PState::On;
            if (on != m_mtp->getState()) m_mtp->setState(on);
        }
    }

public:
    tsl::elm::Element* createUI() override {
        auto* frame = new tsl::elm::OverlayFrame("kaiHEN Tools", APP_VERSION);
        auto* list = new tsl::elm::List();
        bool hasMtp = false;
        if (!g_workerUp) {
            g_plugins.clear();
            for (const auto& n : listPlugins()) {
                g_plugins.push_back(std::make_unique<Plugin>());
                g_plugins.back()->name = n;
            }
        }
        for (size_t i = 0; i < g_plugins.size(); i++)
            if (g_plugins[i]->name == kMtp) {
                hasMtp = true;
                m_mtpIndex = i;
            }

        list->addItem(new tsl::elm::CategoryHeader("USB"));
        if (hasMtp) {
            m_mtp = new tsl::elm::ToggleListItem("MTP (sys-haze)", false);
            m_mtp->setStateChangedListener([this](bool on) {
                act(m_mtpIndex, on ? HenPluginAction_Start : HenPluginAction_Stop);
            });
            list->addItem(m_mtp);
        } else {
            list->addItem(new tsl::elm::ListItem("sys-haze nicht installiert", "", true));
        }

        list->addItem(new tsl::elm::CategoryHeader("Plugins  \uE0E0 an/aus  \uE0E3 neu starten"));
        for (size_t i = 0; i < g_plugins.size(); i++) {
            const std::string n = g_plugins[i]->name;
            auto* item = new tsl::elm::ListItem(isLoader(n) ? n + " (nur \uE0E3)"
                                              : bootOnly(n) ? n + " (nur beim Boot)" : n, "...");
            m_rows.push_back({item, "..."});
            item->setClickListener([this, n, i](u64 keys) {
                const bool restart = keys & KEY_Y;
                if (!(keys & KEY_A) && !restart) return false;
                if (bootOnly(n)) {
                    notify(n + ": nur beim Boot (Neustart im Betrieb laesst Spiele crashen)");
                    return true;
                }
                if (isLoader(n) && !restart) {
                    notify(n + " lädt die Overlays: bleibt an (\uE0E3 startet neu)");
                    return true;
                }
                const PState s = g_plugins[i]->state;
                if (!restart && (!g_plugins[i]->known || (s != PState::On && s != PState::Off))) {
                    notify(n + ": Status noch unbekannt");
                    return true;
                }
                // restarting the loader ends this overlay: kaiHEN starts the loader again
                act(i, restart          ? HenPluginAction_Restart
                       : s == PState::On ? HenPluginAction_Stop
                                         : HenPluginAction_Start);
                return true;
            });
            list->addItem(item);
        }

        list->addItem(new tsl::elm::CategoryHeader("kaiHEN"));
        auto* all = new tsl::elm::ListItem("Alle Plugins neu starten", "\uE0E0");
        all->setClickListener([](u64 keys) {
            if (!(keys & KEY_A)) return false;
            notify(submit({JobKind::RestartAll}) ? "Plugins werden neu gestartet..."
                                                 : "Moment, die letzte Aktion läuft noch");
            return true;
        });
        list->addItem(all);
        list->addItem(new tsl::elm::ListItem("kaiHEN selbst (Hot Reboot)", "App im hbmenu", true));
        list->addItem(new tsl::elm::ListItem("Danach kaiHEN Tools einmal oeffnen:", "", true));
        list->addItem(new tsl::elm::ListItem("macht SeedSwap-Spiele wieder startbar", "", true));

        frame->setContent(list);
        workerStart();
        return frame;
    }

    void update() override {
        std::vector<std::string> notes;
        mutexLock(&g_lock);
        notes.swap(g_notes);
        mutexUnlock(&g_lock);
        if (tsl::notification)
            for (const auto& n : notes) tsl::notification->showNow(n, 22);
        showStates();
    }
};

class ToolsOverlay : public tsl::Overlay {
public:
    void exitServices() override {
        workerStop();
        henClose();
    }
    std::unique_ptr<tsl::Gui> loadInitialGui() override { return initially<ToolsGui>(); }
};

}  // namespace

int main(int argc, char** argv) {
    return tsl::loop<ToolsOverlay>(argc, argv);
}
