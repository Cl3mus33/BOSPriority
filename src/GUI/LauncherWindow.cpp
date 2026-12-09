#include "GUI/LauncherWindow.hpp"
#include "BOSIniMerger.hpp"
#include "BOSLocale.hpp"
#include "GUI/ConflictTableDialog.hpp"
#include "GUI/PluginIniConflictReportDialog.hpp"
#include "GUI/SpidConflictReportDialog.hpp"
#include "LoadOrderFile.hpp"
#include "PluginIniMerger.hpp"
#include "SpidDistrMerger.hpp"
#include "StringUtil.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <exception>
#include <fstream>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/notebook.h>
#include <wx/progdlg.h>
#include <windows.h>

using namespace std;
namespace fs = std::filesystem;

namespace {
constexpr int ID_BROWSE_GAME = wxID_HIGHEST + 10;
constexpr int ID_BROWSE_OUTPUT = wxID_HIGHEST + 11;
constexpr int ID_SCAN = wxID_HIGHEST + 12;
constexpr int ID_MANAGE_CONFLICTS = wxID_HIGHEST + 13;
constexpr int ID_GENERATE = wxID_HIGHEST + 14;
constexpr int ID_LANGUAGE = wxID_HIGHEST + 15;
constexpr int ID_THEME = wxID_HIGHEST + 16;
constexpr int ID_SCAN_SPID = wxID_HIGHEST + 17;
constexpr int ID_BROWSE_LOAD_ORDER = wxID_HIGHEST + 18;
constexpr int ID_SCAN_PLUGIN_INI = wxID_HIGHEST + 19;

constexpr const wchar_t* SETTINGS_FILE_NAME = L"INIPriority_settings.json";
constexpr int BORDER_SIZE = 5;

const wxColour ACCENT_DARK(27, 94, 32); // header banner background
const wxColour ACCENT(56, 142, 60); // section label text
const wxColour ACCENT_TEXT(255, 255, 255); // text on top of ACCENT_DARK

auto makeSectionLabel(wxWindow* parent, const wxString& text) -> wxStaticText*
{
    auto* label = new wxStaticText(parent, wxID_ANY, text);
    wxFont font = label->GetFont();
    font.SetWeight(wxFONTWEIGHT_BOLD);
    label->SetFont(font);
    label->SetForegroundColour(ACCENT);
    return label;
}

// Same "settings file next to the exe" convention as AutoSeasons' AutoSeasons_config.json.
auto getExecutableDir() -> fs::path
{
    array<wchar_t, MAX_PATH> buffer {};
    if (GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())) == 0) {
        return {};
    }
    return fs::path(buffer.data()).parent_path();
}

auto countConflicts(const vector<SwapKey>& keys) -> ptrdiff_t
{
    return ranges::count_if(keys, [](const auto& k) { return k.isRealConflict(); });
}

} // namespace

LauncherWindow::LauncherWindow(const InitParams& initParams)
    : wxDialog(nullptr, wxID_ANY, "INIPriority", wxDefaultPosition, wxSize(680, 600),
               wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    , m_theme(initParams.theme)
{
    // IDI_APPICON is embedded via packaging/icon/INIPriority.rc, which also makes it the exe's own
    // icon in Explorer/the taskbar automatically - this just additionally puts it in the title bar,
    // which a wxDialog (unlike wxFrame) doesn't pick up on its own.
    SetIcon(wxIcon("IDI_APPICON"));

    auto* mainSizer = new wxBoxSizer(wxVERTICAL);

    auto* headerPanel = new wxPanel(this);
    headerPanel->SetBackgroundColour(ACCENT_DARK);
    auto* headerSizer = new wxBoxSizer(wxHORIZONTAL);
    auto* headerTitle = new wxStaticText(headerPanel, wxID_ANY, "INIPriority");
    wxFont headerFont = headerTitle->GetFont();
    headerFont.SetPointSize(headerFont.GetPointSize() + 4);
    headerFont.SetWeight(wxFONTWEIGHT_BOLD);
    headerTitle->SetFont(headerFont);
    headerTitle->SetForegroundColour(ACCENT_TEXT);
    headerSizer->Add(headerTitle, 0, wxALL | wxALIGN_CENTER_VERTICAL, BORDER_SIZE * 2);
    headerPanel->SetSizerAndFit(headerSizer);
    mainSizer->Add(headerPanel, 0, wxEXPAND);

    auto* notebook = new wxNotebook(this, wxID_ANY);

    // "General" tab - the actual per-run controls.
    auto* generalPanel = new wxPanel(notebook);
    auto* topSizer = new wxBoxSizer(wxVERTICAL);

    auto* introText = new wxStaticText(generalPanel, wxID_ANY,
        BOSTr("launcher.intro",
            "Lets you set an explicit priority order for Base Object Swapper *_SWAP.ini files, "
            "instead of relying on BOS's own alphabetical-filename rule."));
    introText->Wrap(620);
    topSizer->Add(introText, 0, wxALL, BORDER_SIZE * 2);

    auto* warning = new wxStaticText(generalPanel, wxID_ANY,
        BOSTr("launcher.warning",
            "If you use Mod Organizer 2 or Vortex, run INIPriority through its tool list/dashboard, "
            "not by double-clicking the exe in Explorer - otherwise it only sees your real Data "
            "folder, not your installed mods."));
    warning->SetForegroundColour(wxColour(180, 95, 0)); // amber - distinct from ACCENT, reads as caution
    warning->Wrap(620);
    topSizer->Add(warning, 0, wxLEFT | wxRIGHT | wxTOP, BORDER_SIZE * 2);

    auto* gameLocationLabel = makeSectionLabel(
        generalPanel, BOSTr("launcher.gameLocation.label", "Game Location (folder containing Data\\)"));
    topSizer->Add(gameLocationLabel, 0, wxLEFT | wxRIGHT | wxTOP, BORDER_SIZE * 2);

    auto* gameSizer = new wxBoxSizer(wxHORIZONTAL);
    m_gamePathCtrl = new wxTextCtrl(generalPanel, wxID_ANY, initParams.gameDir);
    gameSizer->Add(m_gamePathCtrl, 1, wxALL | wxEXPAND, BORDER_SIZE);
    gameSizer->Add(new wxButton(generalPanel, ID_BROWSE_GAME, BOSTr("launcher.browse", "Browse...")), 0, wxALL,
                   BORDER_SIZE);
    topSizer->Add(gameSizer, 0, wxEXPAND | wxLEFT | wxRIGHT, BORDER_SIZE);

    auto* outputLocationLabel = makeSectionLabel(
        generalPanel, BOSTr("launcher.outputLocation.label", "Output Location (dedicated mod)"));
    topSizer->Add(outputLocationLabel, 0, wxLEFT | wxRIGHT | wxTOP, BORDER_SIZE * 2);

    auto* outSizer = new wxBoxSizer(wxHORIZONTAL);
    m_outputPathCtrl = new wxTextCtrl(generalPanel, wxID_ANY, initParams.outputDir);
    outSizer->Add(m_outputPathCtrl, 1, wxALL | wxEXPAND, BORDER_SIZE);
    outSizer->Add(new wxButton(generalPanel, ID_BROWSE_OUTPUT, BOSTr("launcher.browse", "Browse...")), 0, wxALL,
                  BORDER_SIZE);
    topSizer->Add(outSizer, 0, wxEXPAND | wxLEFT | wxRIGHT, BORDER_SIZE);

    auto* loadOrderLabel = makeSectionLabel(
        generalPanel, BOSTr("launcher.loadOrderFile.label", "Load Order File (plugins.txt)"));
    topSizer->Add(loadOrderLabel, 0, wxLEFT | wxRIGHT | wxTOP, BORDER_SIZE * 2);

    auto* loadOrderSizer = new wxBoxSizer(wxHORIZONTAL);
    m_loadOrderPathCtrl = new wxTextCtrl(generalPanel, wxID_ANY, initParams.loadOrderFilePath);
    loadOrderSizer->Add(m_loadOrderPathCtrl, 1, wxALL | wxEXPAND, BORDER_SIZE);
    loadOrderSizer->Add(new wxButton(generalPanel, ID_BROWSE_LOAD_ORDER, BOSTr("launcher.browse", "Browse...")), 0,
                         wxALL, BORDER_SIZE);
    topSizer->Add(loadOrderSizer, 0, wxEXPAND | wxLEFT | wxRIGHT, BORDER_SIZE);

    m_dryRunCheck = new wxCheckBox(generalPanel, wxID_ANY, BOSTr("launcher.dryRun", "Preview only (dry run)"));
    topSizer->Add(m_dryRunCheck, 0, wxALL, BORDER_SIZE * 2);

    auto* actionSizer = new wxBoxSizer(wxHORIZONTAL);
    actionSizer->Add(new wxButton(generalPanel, ID_SCAN, BOSTr("launcher.scanButton", "Scan Mods")), 0, wxALL,
                     BORDER_SIZE);
    m_manageConflictsButton
        = new wxButton(generalPanel, ID_MANAGE_CONFLICTS, BOSTr("launcher.manageConflictsButton", "Manage Conflicts..."));
    m_manageConflictsButton->Disable();
    actionSizer->Add(m_manageConflictsButton, 0, wxALL, BORDER_SIZE);
    m_generateButton = new wxButton(generalPanel, ID_GENERATE, BOSTr("launcher.generateButton", "Generate"));
    m_generateButton->Disable();
    actionSizer->Add(m_generateButton, 0, wxALL, BORDER_SIZE);
    m_scanSpidButton
        = new wxButton(generalPanel, ID_SCAN_SPID, BOSTr("launcher.scanSpidButton", "Scan SPID Conflicts (beta)"));
    actionSizer->Add(m_scanSpidButton, 0, wxALL, BORDER_SIZE);
    m_scanPluginIniButton = new wxButton(
        generalPanel, ID_SCAN_PLUGIN_INI, BOSTr("launcher.scanPluginIniButton", "Scan Plugin INI Conflicts (beta)"));
    actionSizer->Add(m_scanPluginIniButton, 0, wxALL, BORDER_SIZE);
    topSizer->Add(actionSizer, 0, wxLEFT, BORDER_SIZE);

    auto* logLabel = makeSectionLabel(generalPanel, BOSTr("launcher.logLabel", "Log"));
    topSizer->Add(logLabel, 0, wxLEFT | wxRIGHT | wxTOP, BORDER_SIZE * 2);

    m_logCtrl = new wxTextCtrl(generalPanel, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                                wxTE_MULTILINE | wxTE_READONLY);
    topSizer->Add(m_logCtrl, 1, wxALL | wxEXPAND, BORDER_SIZE);

    generalPanel->SetSizer(topSizer);
    notebook->AddPage(generalPanel, BOSTr("launcher.tab.general", "General"));

    // "Options" tab - app-wide preferences (language, theme) rather than per-run settings.
    auto* optionsPanel = new wxPanel(notebook);
    auto* optionsSizer = new wxBoxSizer(wxVERTICAL);

    auto* languageLabel = makeSectionLabel(optionsPanel, BOSTr("launcher.language.label", "Language"));
    optionsSizer->Add(languageLabel, 0, wxLEFT | wxRIGHT | wxTOP, BORDER_SIZE * 2);

    m_languages = BOSLocale::getAvailableLanguages();
    wxArrayString languageChoices;
    int selectedLanguageIndex = 0;
    for (size_t i = 0; i < m_languages.size(); ++i) {
        languageChoices.Add(m_languages[i].displayName);
        if (m_languages[i].code == BOSLocale::getCurrentLanguage()) {
            selectedLanguageIndex = static_cast<int>(i);
        }
    }
    m_languageChoice = new wxChoice(optionsPanel, ID_LANGUAGE, wxDefaultPosition, wxDefaultSize, languageChoices);
    if (!m_languages.empty()) {
        m_languageChoice->SetSelection(selectedLanguageIndex);
    }
    optionsSizer->Add(m_languageChoice, 0, wxEXPAND | wxALL, BORDER_SIZE);

    // Theme selector - same immediate-relaunch pattern as the language selector, except this one
    // needs a full process restart rather than an in-process rebuild - see main.cpp.
    auto* themeLabel = makeSectionLabel(optionsPanel, BOSTr("launcher.theme.label", "Theme"));
    optionsSizer->Add(themeLabel, 0, wxLEFT | wxRIGHT | wxTOP, BORDER_SIZE * 2);

    wxArrayString themeChoices;
    themeChoices.Add(BOSTr("launcher.theme.system", "System"));
    themeChoices.Add(BOSTr("launcher.theme.light", "Light"));
    themeChoices.Add(BOSTr("launcher.theme.dark", "Dark"));
    m_themeChoice = new wxChoice(optionsPanel, ID_THEME, wxDefaultPosition, wxDefaultSize, themeChoices);
    int selectedThemeIndex = 0;
    if (initParams.theme == "light") {
        selectedThemeIndex = 1;
    } else if (initParams.theme == "dark") {
        selectedThemeIndex = 2;
    }
    m_themeChoice->SetSelection(selectedThemeIndex);
    optionsSizer->Add(m_themeChoice, 0, wxEXPAND | wxALL, BORDER_SIZE);

    optionsPanel->SetSizer(optionsSizer);
    notebook->AddPage(optionsPanel, BOSTr("launcher.tab.options", "Options"));

    mainSizer->Add(notebook, 1, wxEXPAND | wxALL, BORDER_SIZE);
    SetSizer(mainSizer);

    Bind(wxEVT_BUTTON, &LauncherWindow::onBrowseGame, this, ID_BROWSE_GAME);
    Bind(wxEVT_BUTTON, &LauncherWindow::onBrowseOutput, this, ID_BROWSE_OUTPUT);
    Bind(wxEVT_BUTTON, &LauncherWindow::onScan, this, ID_SCAN);
    Bind(wxEVT_BUTTON, &LauncherWindow::onManageConflicts, this, ID_MANAGE_CONFLICTS);
    Bind(wxEVT_BUTTON, &LauncherWindow::onGenerate, this, ID_GENERATE);
    Bind(wxEVT_BUTTON, &LauncherWindow::onScanSpid, this, ID_SCAN_SPID);
    Bind(wxEVT_BUTTON, &LauncherWindow::onBrowseLoadOrder, this, ID_BROWSE_LOAD_ORDER);
    Bind(wxEVT_BUTTON, &LauncherWindow::onScanPluginIni, this, ID_SCAN_PLUGIN_INI);
    Bind(wxEVT_CHOICE, &LauncherWindow::onLanguageChanged, this, ID_LANGUAGE);
    Bind(wxEVT_CHOICE, &LauncherWindow::onThemeChanged, this, ID_THEME);

    log(BOSTr("log.gameLocationHint",
        "Point \"Game Location\" at the folder that contains Data\\ (your Skyrim install, or "
        "wherever your mod manager launches the game from) - not the MO2 instance folder."));
    log(BOSTr("log.usvfsHint",
        "INIPriority reads it exactly like the game would: if launched through MO2/Vortex, that "
        "path transparently shows your merged mod view; there is no need to separately resolve "
        "where your instance or mods folders live."));

    // Deferred: ShowModal() hasn't started pumping events yet at this point in construction -
    // calling EndModal() from here directly would have nothing to unwind. CallAfter runs once
    // the event loop is actually running.
    CallAfter([this] { autoScanOnLaunch(); });
}

LauncherWindow::~LauncherWindow()
{
    // Should already be finished by now in every real path (the progress dialog performScan()
    // shows is app-modal, so there's no way to reach window destruction while a scan is still
    // running) - joining here regardless is just the safe fallback instead of std::terminate()
    // from destroying a still-joinable thread.
    if (m_scanThread.joinable()) {
        m_scanThread.join();
    }
}

auto LauncherWindow::getParams() const -> InitParams
{
    InitParams params;
    params.gameDir = m_gamePathCtrl->GetValue();
    params.outputDir = m_outputPathCtrl->GetValue();
    params.loadOrderFilePath = m_loadOrderPathCtrl->GetValue();
    params.theme = m_theme;
    return params;
}

void LauncherWindow::log(const wxString& msg)
{
    m_logCtrl->AppendText(msg + "\n");
}

void LauncherWindow::updateButtonStates()
{
    const bool hasKeys = !m_keys.empty();
    const bool hasConflicts = countConflicts(m_keys) > 0;
    m_manageConflictsButton->Enable(hasConflicts);
    m_generateButton->Enable(hasKeys);
}

void LauncherWindow::onBrowseGame(wxCommandEvent& /*event*/)
{
    wxDirDialog dlg(this, BOSTr("launcher.gameLocation.dialogTitle", "Select Game Location (folder containing Data)"),
                     m_gamePathCtrl->GetValue());
    if (dlg.ShowModal() == wxID_OK) {
        m_gamePathCtrl->SetValue(dlg.GetPath());
    }
}

void LauncherWindow::onBrowseOutput(wxCommandEvent& /*event*/)
{
    wxDirDialog dlg(this, BOSTr("launcher.outputLocation.dialogTitle", "Select output folder"),
                     m_outputPathCtrl->GetValue());
    if (dlg.ShowModal() == wxID_OK) {
        m_outputPathCtrl->SetValue(dlg.GetPath());
    }
}

void LauncherWindow::onBrowseLoadOrder(wxCommandEvent& /*event*/)
{
    wxFileDialog dlg(this, BOSTr("launcher.loadOrderFile.dialogTitle", "Select plugins.txt"), "",
                      m_loadOrderPathCtrl->GetValue(),
                      "plugins.txt|plugins.txt|Text files (*.txt)|*.txt|All files|*.*",
                      wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) {
        m_loadOrderPathCtrl->SetValue(dlg.GetPath());
    }
}

void LauncherWindow::applySavedDecisions(vector<SwapKey>& keys) const
{
    const fs::path outputDir(m_outputPathCtrl->GetValue().ToStdWstring());
    BOSIniMerger::applyDecisions(keys, outputDir / BOS_PRIORITY_DECISIONS_FILE_NAME);
}

void LauncherWindow::applySavedTypePriorities(vector<SwapKey>& keys)
{
    const fs::path outputDir(m_outputPathCtrl->GetValue().ToStdWstring());
    const auto priorities = BOSIniMerger::loadTypePriorities(outputDir / BOS_PRIORITY_TYPE_RANKING_FILE_NAME);
    if (!priorities.empty()) {
        // Visible confirmation that a saved ranking was actually found and is being reapplied -
        // otherwise there's no way to tell "no ranking saved" apart from "ranking silently didn't
        // take" just by looking at the log.
        log(wxString::Format(
            BOSTr("log.rankingReapplied", "Reapplied saved file-priority ranking (%zu type(s))."),
            priorities.size()));
    }
    BOSIniMerger::applyTypePriorities(keys, priorities);
}

void LauncherWindow::saveDecisions() const
{
    const fs::path outputDir(m_outputPathCtrl->GetValue().ToStdWstring());
    if (outputDir.empty()) {
        return;
    }
    BOSIniMerger::saveDecisions(m_keys, outputDir / BOS_PRIORITY_DECISIONS_FILE_NAME);
}

void LauncherWindow::performScan(function<void()> onComplete)
{
    const fs::path gameDir(m_gamePathCtrl->GetValue().ToStdWstring());

    if (m_scanThread.joinable()) {
        m_scanThread.join(); // a previous scan's completion already ran - this just reclaims it
    }

    // Scanning through every plugin in Data to resolve EditorID-based swaps can take a real,
    // noticeable while on a large modlist. BOSIniMerger::scan() only reads files and touches no wx
    // state, so it's safe to run on its own thread while this dialog stays responsive and an
    // indeterminate progress dialog (app-modal - nothing else to interact with mid-scan anyway)
    // pulses instead of the window just looking hung.
    auto* progress = new wxProgressDialog(BOSTr("dialog.scanning.title", "Scanning..."),
        BOSTr("dialog.scanning.message",
            "Scanning Data\\ for *_SWAP.ini files... this can take a while on a large modlist."),
        100, this, wxPD_APP_MODAL | wxPD_ELAPSED_TIME);

    auto* timer = new wxTimer(this);
    timer->Bind(wxEVT_TIMER, [progress](wxTimerEvent&) { progress->Pulse(); });
    timer->Start(100);

    m_scanThread = thread([this, gameDir, progress, timer, onComplete = std::move(onComplete)]() mutable {
        auto keys = BOSIniMerger::scan(gameDir);
        // CallAfter on `this` (not wxTheApp): wx ties a pending call queued this way to the
        // handler's own lifetime and cancels it automatically if the handler is destroyed first -
        // exactly the safety this needs, since the lambda below captures `this` and this call is
        // itself made from the background thread (documented thread-safe since wx 3.0).
        this->CallAfter(
            [this, gameDir, keys = std::move(keys), progress, timer, onComplete = std::move(onComplete)]() mutable {
                timer->Stop();
                delete timer; // wxTimer isn't a wxWindow - no Destroy(), just delete it directly
                progress->Destroy();

                m_keys = std::move(keys);
                // Ranking first, specific per-key decisions second - a saved decision is a more
                // deliberate, targeted choice than a general file ranking and should win where
                // both apply, same reasoning as the CLI's --file-priority-before-applyDecisions
                // ordering.
                applySavedTypePriorities(m_keys);
                applySavedDecisions(m_keys);

                // scan() already safely ignores its own previous output (blanked stand-ins,
                // zzzz_AIO_SWAP.ini) - but if any showed up in Data at all, it almost certainly means
                // the Output mod is currently ENABLED in the mod manager, masking every original
                // source ini it already blanked. Left undetected this looks like "INIPriority
                // stopped finding conflicts" with no obvious cause.
                if (const auto activeOutputCount = BOSIniMerger::countActiveOutputFiles(gameDir);
                    activeOutputCount > 0) {
                    const wxString message = wxString::Format(
                        BOSTr("dialog.outputActive.message",
                            "Found %d file(s) in Data that are INIPriority's own previous output "
                            "(blanked originals, or zzzz_AIO_SWAP.ini). This almost always means your "
                            "Output mod is currently enabled in your mod manager - while it is, "
                            "INIPriority only sees its own blanked files instead of the real ones, "
                            "so this scan will find far fewer conflicts than actually exist "
                            "(possibly none). Disable the Output mod, then scan again."),
                        activeOutputCount);
                    log(message);
                    wxMessageBox(message, BOSTr("dialog.outputActive.title", "Output mod appears to be active"),
                                  wxOK | wxICON_WARNING, this);
                }

                const auto layout = BOSIniMerger::detectLayout(gameDir);
                log(wxString::Format(
                    BOSTr("log.scanFolder", "Read *_SWAP.ini from: %s (%s)"),
                    BOSIniMerger::sourceFolder(gameDir, layout).wstring(),
                    layout == BosLayout::Folder ? BOSTr("log.layoutFolder", "BOS 4.x layout")
                                                : BOSTr("log.layoutLegacy", "legacy BOS 3.x layout")));
                if (layout == BosLayout::Folder) {
                    if (const auto ignored = BOSIniMerger::countIgnoredLegacyFiles(gameDir); ignored > 0) {
                        log(wxString::Format(
                            BOSTr("log.legacyIgnored",
                                "Warning: %d *_SWAP.ini file(s) in Data\\ are NOT loaded by BOS 4.x "
                                "(it only reads Data\\BaseObjectSwapper) and were ignored. Move them there "
                                "(or use powerofthree's Config Updater) so they take part."),
                            ignored));
                    }
                }

                const auto conflictCount = countConflicts(m_keys);
                log(wxString::Format(
                    BOSTr("log.foundKeys", "Found %zu key(s), %lld in conflict."), m_keys.size(), conflictCount));
                if (!m_keys.empty() && conflictCount == 0) {
                    log(BOSTr("log.noConflictsHint",
                        "No conflicts - BOS will already produce the correct result directly from "
                        "these files, nothing needs generating. Generate is still there if you just "
                        "want a single consolidated ini (e.g. to tidy up a modlist), but it's "
                        "optional."));
                }
                updateButtonStates();
                saveSettings();

                if (onComplete) {
                    onComplete();
                }
            });
    });
}

void LauncherWindow::onScan(wxCommandEvent& /*event*/)
{
    const fs::path gameDir(m_gamePathCtrl->GetValue().ToStdWstring());
    if (gameDir.empty()) {
        log(BOSTr("log.pickGameLocation", "Pick a Game Location first."));
        return;
    }

    performScan();
}

void LauncherWindow::onScanSpid(wxCommandEvent& /*event*/)
{
    const fs::path gameDir(m_gamePathCtrl->GetValue().ToStdWstring());
    if (gameDir.empty()) {
        log(BOSTr("log.pickGameLocation", "Pick a Game Location first."));
        return;
    }

    auto groups = SpidDistrMerger::scan(gameDir);
    const auto conflictCount = ranges::count_if(groups, [](const auto& g) { return g.isRealConflict(); });
    log(wxString::Format(
        BOSTr("log.spidScanResult", "SPID scan: %d Outfit/SleepOutfit/Skin group(s) found, %d in conflict."),
        static_cast<int>(groups.size()), static_cast<int>(conflictCount)));

    SpidConflictReportDialog dlg(this, std::move(groups));
    dlg.ShowModal();
}

void LauncherWindow::onScanPluginIni(wxCommandEvent& /*event*/)
{
    const fs::path gameDir(m_gamePathCtrl->GetValue().ToStdWstring());
    if (gameDir.empty()) {
        log(BOSTr("log.pickGameLocation", "Pick a Game Location first."));
        return;
    }
    const fs::path loadOrderPath(m_loadOrderPathCtrl->GetValue().ToStdWstring());
    if (loadOrderPath.empty()) {
        log(BOSTr("log.pickLoadOrderFile", "Pick a Load Order File (plugins.txt) first."));
        return;
    }

    const auto loadOrder = LoadOrderFile::load(loadOrderPath);
    auto groups = PluginIniMerger::scan(gameDir, loadOrder);
    const auto conflictCount = ranges::count_if(groups, [](const auto& g) { return g.isRealConflict(); });
    log(wxString::Format(BOSTr("log.pluginIniScanResult", "Plugin INI scan: %d group(s) found, %d in conflict."),
        static_cast<int>(groups.size()), static_cast<int>(conflictCount)));

    PluginIniConflictReportDialog dlg(this, std::move(groups));
    dlg.ShowModal();
}

void LauncherWindow::saveSettings() const
{
    const auto dir = getExecutableDir();
    if (dir.empty()) {
        return;
    }

    nlohmann::json json;
    json["gameDir"] = StringUtil::utf16ToUtf8(m_gamePathCtrl->GetValue().ToStdWstring());
    json["outputDir"] = StringUtil::utf16ToUtf8(m_outputPathCtrl->GetValue().ToStdWstring());
    json["loadOrderFilePath"] = StringUtil::utf16ToUtf8(m_loadOrderPathCtrl->GetValue().ToStdWstring());
    json["uiLanguage"] = BOSLocale::getCurrentLanguage();
    json["uiTheme"] = StringUtil::utf16ToUtf8(m_theme.ToStdWstring());

    try {
        ofstream out(dir / SETTINGS_FILE_NAME);
        out.exceptions(ios::failbit | ios::badbit);
        out << json.dump(2);
    } catch (const exception&) {
        // Best-effort only - losing this file just means Game/Output/language/theme won't be
        // remembered next launch, not worth surfacing to the user over.
    }
}

void LauncherWindow::autoScanOnLaunch()
{
    const fs::path gameDir(m_gamePathCtrl->GetValue().ToStdWstring());
    const fs::path outputDir(m_outputPathCtrl->GetValue().ToStdWstring());
    if (gameDir.empty() || outputDir.empty()) {
        return; // nothing remembered from a previous run - wait for the user
    }

    log(BOSTr("log.autoScanning", "Remembered Game/Output locations from last time - scanning automatically..."));
    performScan([this] {
        if (m_keys.empty()) {
            return; // likely a stale/misconfigured path - let the user notice and fix it themselves
        }

        if (countConflicts(m_keys) > 0) {
            return; // there's real work to do, leave the window open on it
        }

        wxMessageDialog dlg(this,
            BOSTr("dialog.nothingToManage.message",
                "Scanned automatically and found no conflicts - BOS will already produce the correct "
                "result directly from these files, nothing needs generating. Generating a single "
                "consolidated ini is still there if you want one (e.g. to tidy up a modlist), but it's "
                "entirely optional. Close INIPriority?"),
            BOSTr("dialog.nothingToManage.title", "Nothing to manage"), wxYES_NO | wxICON_INFORMATION);
        dlg.SetYesNoLabels(BOSTr("dialog.nothingToManage.close", "Close INIPriority"),
                            BOSTr("dialog.nothingToManage.keepOpen", "Keep Open"));
        if (dlg.ShowModal() == wxID_YES) {
            EndModal(wxID_CANCEL);
        }
    });
}

void LauncherWindow::onManageConflicts(wxCommandEvent& /*event*/)
{
    const fs::path outputDir(m_outputPathCtrl->GetValue().ToStdWstring());
    ConflictTableDialog dlg(this, m_keys, outputDir);
    if (dlg.ShowModal() != wxID_OK) {
        return;
    }

    m_keys = dlg.getKeys();
    try {
        saveDecisions();
        log(BOSTr("log.decisionsSaved",
            "Conflict decisions updated and saved - remembered next time you scan this output folder."));
    } catch (const exception& e) {
        log(wxString::Format(
            BOSTr("log.decisionsSaveFailed", "Could not save conflict decisions: %s"), e.what()));
    }
    updateButtonStates();
}

void LauncherWindow::onGenerate(wxCommandEvent& /*event*/)
{
    if (m_keys.empty()) {
        log(BOSTr("log.nothingToMerge", "Nothing to merge - Scan Mods first."));
        return;
    }

    const fs::path outputDir(m_outputPathCtrl->GetValue().ToStdWstring());
    if (outputDir.empty()) {
        log(BOSTr("log.pickOutputLocation", "Pick an output folder first."));
        return;
    }

    const bool dryRun = m_dryRunCheck->GetValue();

    try {
        const fs::path gameDir(m_gamePathCtrl->GetValue().ToStdWstring());
        const auto layout = BOSIniMerger::detectLayout(gameDir);
        const auto stats = BOSIniMerger::merge(m_keys, outputDir, dryRun, layout);

        const wxString status = dryRun ? BOSTr("log.preview", "Preview") : BOSTr("log.done", "Done");
        const wxString writtenWord
            = dryRun ? BOSTr("log.wouldBeWritten", "would be written") : BOSTr("log.written", "written");
        log(wxString::Format(
            BOSTr("log.resultLine", "%s: %d file(s) read, %d line(s) read, %d key(s) overridden by priority, %d line(s) %s."),
            status, stats.filesRead, stats.linesRead, stats.keysOverridden, stats.linesWritten, writtenWord));

        if (!dryRun) {
            log(wxString::Format(BOSTr("log.wrote", "Wrote %s"), BOSIniMerger::outputFilePath(outputDir, layout).wstring()));
            log(BOSTr("log.blankedHint",
                "Original source ini files were replaced with empty stand-ins in this output "
                "folder - only zzzz_AIO_SWAP.ini is active now."));
        }
    } catch (const exception& e) {
        log(wxString::Format(BOSTr("log.generationAborted", "Generation aborted: %s"), e.what()));
    }
}

void LauncherWindow::onLanguageChanged(wxCommandEvent& /*event*/)
{
    const int selection = m_languageChoice->GetSelection();
    if (selection == wxNOT_FOUND) {
        return;
    }

    const auto& selectedLang = m_languages.at(static_cast<size_t>(selection));
    if (selectedLang.code == BOSLocale::getCurrentLanguage()) {
        return;
    }

    BOSLocale::init(getExecutableDir() / "INIPriority_translations", selectedLang.code);
    saveSettings();
    EndModal(RESULT_RELAUNCH);
}

void LauncherWindow::onThemeChanged(wxCommandEvent& /*event*/)
{
    switch (m_themeChoice->GetSelection()) {
    case 1:
        m_theme = "light";
        break;
    case 2:
        m_theme = "dark";
        break;
    default:
        m_theme = "system";
        break;
    }

    // Unlike a language change, this needs a full process restart, not just an internal rebuild -
    // wx's MSW dark mode support turned out to be a one-way switch once enabled for a process, so
    // an in-process relaunch can't reliably get back to a lighter appearance after a darker one.
    // See main.cpp's handling of RESULT_RESTART.
    saveSettings();
    EndModal(RESULT_RESTART);
}
