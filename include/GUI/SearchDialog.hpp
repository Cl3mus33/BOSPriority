#pragma once

#include "SwapSearch.hpp"

#include <vector>
#include <wx/listctrl.h>
#include <wx/srchctrl.h>
#include <wx/wx.h>

/// Read-only search over every line of every *_SWAP.ini: type a FormID, EditorID, plugin, file or
/// mesh name, and the matching lines are listed with the file they come from.
class SearchDialog : public wxDialog {
public:
    /// outputModActive: the tool's own output is visible in Data, so results come from the merged
    /// file rather than the original ones - the dialog says so.
    SearchDialog(wxWindow* parent, std::vector<SwapSearch::Line> lines, bool outputModActive);

private:
    /// Virtual list: a large modlist has thousands of lines, too many to re-insert on each keystroke.
    class ResultList : public wxListCtrl {
    public:
        ResultList(wxWindow* parent, const std::vector<SwapSearch::Line>& lines, const std::vector<size_t>& matches);

    private:
        wxString OnGetItemText(long item, long column) const override;

        const std::vector<SwapSearch::Line>& m_lines;
        const std::vector<size_t>& m_matches;
    };

    void applyQuery();
    void showDetail(long row);

    std::vector<SwapSearch::Line> m_lines;
    std::vector<size_t> m_matches; // indices into m_lines, in list order

    wxSearchCtrl* m_query = nullptr;
    wxStaticText* m_countLabel = nullptr;
    ResultList* m_list = nullptr;
    wxTextCtrl* m_detail = nullptr; // the selected line in full, selectable for copying
};
