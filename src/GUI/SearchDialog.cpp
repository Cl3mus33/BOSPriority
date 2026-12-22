#include "GUI/SearchDialog.hpp"

#include "BOSLocale.hpp"

using namespace std;

namespace {

auto toWx(const string& s) -> wxString
{
    auto converted = wxString::FromUTF8(s);
    // Some inis/plugins aren't UTF-8 - show their bytes rather than an empty cell.
    return converted.empty() && !s.empty() ? wxString(s.c_str(), wxConvISO8859_1) : converted;
}

auto joinObjects(const SwapSearch::Line& line, const char* separator) -> string
{
    string joined;
    for (const auto& object : line.objects) {
        joined += (joined.empty() ? "" : separator) + object;
    }
    return joined;
}

} // namespace

SearchDialog::ResultList::ResultList(
    wxWindow* parent, const vector<SwapSearch::Line>& lines, const vector<size_t>& matches)
    : wxListCtrl(parent, wxID_ANY, wxDefaultPosition, wxSize(-1, 300), wxLC_REPORT | wxLC_VIRTUAL | wxLC_SINGLE_SEL)
    , m_lines(lines)
    , m_matches(matches)
{
    InsertColumn(0, BOSTr("search.column.file", "File"), wxLIST_FORMAT_LEFT, 200);
    InsertColumn(1, BOSTr("search.column.section", "Section"), wxLIST_FORMAT_LEFT, 100);
    InsertColumn(2, BOSTr("search.column.line", "Line"), wxLIST_FORMAT_LEFT, 280);
    InsertColumn(3, BOSTr("search.column.objects", "Object (mesh)"), wxLIST_FORMAT_LEFT, 320);
}

wxString SearchDialog::ResultList::OnGetItemText(long item, long column) const
{
    if (item < 0 || static_cast<size_t>(item) >= m_matches.size()) {
        return {};
    }
    const auto& line = m_lines[m_matches[static_cast<size_t>(item)]];
    switch (column) {
    case 0:
        return toWx(line.sourceFile);
    case 1:
        return toWx(line.section);
    case 2:
        return toWx(line.text);
    default:
        return toWx(joinObjects(line, "; "));
    }
}

SearchDialog::SearchDialog(wxWindow* parent, vector<SwapSearch::Line> lines, bool outputModActive)
    : wxDialog(parent, wxID_ANY, BOSTr("search.title", "Search *_SWAP.ini files"), wxDefaultPosition,
          wxSize(960, 620), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
    , m_lines(std::move(lines))
{
    auto* topSizer = new wxBoxSizer(wxVERTICAL);

    auto intro = BOSTr("search.intro",
        "Type a FormID (the one shown by the game console works too), an EditorID, a plugin, a file "
        "name or a mesh name such as sgrate01. A scale(...) in a line changes the object's size.");
    if (outputModActive) {
        intro += "\n\n"
            + BOSTr("search.outputActive",
                "Your Output mod is enabled, so lines are shown from the merged file. Disable it to see "
                "which original file each line comes from.");
    }
    auto* introText = new wxStaticText(this, wxID_ANY, intro);
    introText->Wrap(920);
    topSizer->Add(introText, 0, wxALL, 10);

    m_query = new wxSearchCtrl(this, wxID_ANY);
    topSizer->Add(m_query, 0, wxLEFT | wxRIGHT | wxEXPAND, 10);

    m_countLabel = new wxStaticText(this, wxID_ANY, wxString());
    topSizer->Add(m_countLabel, 0, wxALL, 10);

    m_list = new ResultList(this, m_lines, m_matches);
    topSizer->Add(m_list, 1, wxLEFT | wxRIGHT | wxEXPAND, 10);

    m_detail = new wxTextCtrl(
        this, wxID_ANY, "", wxDefaultPosition, wxSize(-1, 100), wxTE_MULTILINE | wxTE_READONLY);
    topSizer->Add(m_detail, 0, wxALL | wxEXPAND, 10);

    topSizer->Add(new wxButton(this, wxID_CANCEL, BOSTr("search.close", "Close")), 0,
                  wxLEFT | wxRIGHT | wxBOTTOM | wxALIGN_RIGHT, 10);
    SetSizer(topSizer);

    m_query->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { applyQuery(); });
    m_list->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& event) { showDetail(event.GetIndex()); });

    applyQuery();
    m_query->SetFocus();
    CentreOnParent();
}

void SearchDialog::applyQuery()
{
    // Deselect first: the row numbers are about to mean different lines.
    if (const long selected = m_list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED); selected != -1) {
        m_list->SetItemState(selected, 0, wxLIST_STATE_SELECTED);
    }
    m_detail->Clear();

    m_matches = SwapSearch::find(m_lines, string(m_query->GetValue().utf8_str()));
    m_list->SetItemCount(static_cast<long>(m_matches.size()));
    m_list->Refresh();
    m_countLabel->SetLabel(wxString::Format(BOSTr("search.count", "%zu of %zu line(s)"),
        m_matches.size(), m_lines.size()));
}

void SearchDialog::showDetail(long row)
{
    if (row < 0 || static_cast<size_t>(row) >= m_matches.size()) {
        return;
    }
    const auto& line = m_lines[m_matches[static_cast<size_t>(row)]];
    m_detail->SetValue(toWx(line.sourceFile + "  " + line.section + "\n" + line.text + "\n" + joinObjects(line, "\n")));
}
