#pragma once

#include "db.h"
#include "tui.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

// Restores what was on screen before a dialog opened, both between frames and
// when the dialog closes.
class Backdrop {
public:
    explicit Backdrop(Tui& t) : tui_(t), cells_(t.snapshot()) {}
    ~Backdrop() { tui_.restore(cells_); }
    void draw() { tui_.restore(cells_); }

    Backdrop(const Backdrop&) = delete;
    Backdrop& operator=(const Backdrop&) = delete;

private:
    Tui& tui_;
    std::vector<Cell> cells_;
};

// Editable UTF-8 text with a cursor. Used for one-line inputs and, with
// multiline set, for the SQL editor.
struct TextBuffer {
    std::string text;
    size_t cursor = 0;  // byte offset, always on a character boundary
    bool multiline = false;
    int scrollX = 0;
    int scrollY = 0;

    void set(const std::string& s);
    void insert(const std::string& s);
    bool handle(const KeyEvent& k);  // true when the key was consumed
    void draw(Tui& t, const Rect& r, const Style& style, bool focused, bool sql = false);
};

Rect centered(const Tui& t, int height, int width);
void drawDialog(Tui& t, const Rect& r, const std::string& title, const Style& border = theme::BorderFocus);
void drawButton(Tui& t, int y, int x, const std::string& label, bool focused);

int popupMenu(Tui& t, const std::string& title, const std::vector<std::string>& items, int selected = 0);
bool confirmBox(Tui& t, const std::string& title, const std::string& message, bool danger = false);
void messageBox(Tui& t, const std::string& title, const std::string& text, bool error = false);
std::optional<std::string> inputBox(Tui& t, const std::string& title, const std::string& label,
                                    const std::string& initial = {}, bool secret = false);
std::optional<std::string> editorBox(Tui& t, const std::string& title, const std::string& initial);

// ---- connection form ------------------------------------------------------

struct ConnField {
    std::string label;
    std::string value;
    bool secret = false;   // shown as stars
    std::string hint;      // explained on the bottom line while the field has the cursor
};

// Tries a connection with the values entered; true when it worked. `message` is shown either way.
using ConnTest = std::function<bool(const std::vector<ConnField>&, std::string& message)>;

// Values to choose from for one field (the databases on the server), fetched with Ctrl+L.
struct ConnChoices {
    size_t field = 0;
    std::function<std::vector<std::string>(const std::vector<ConnField>&, std::string& error)> fetch;
};

// Every parameter on one screen, with a Test button. Returns true when the user chose Connect (the
// fields hold the values), false on Cancel. `focus` is the field that starts with the cursor.
bool connectionForm(Tui& t, const std::string& title, std::vector<ConnField>& fields, const ConnTest& test,
                    size_t focus = 0, const ConnChoices& choices = {});

// ---- row editor dialog ----------------------------------------------------

enum class FieldState { UseDefault, Null, Text };

struct FormField {
    std::string name;
    std::string type;
    bool primaryKey = false;
    bool notNull = false;
    bool numeric = false;   // INTEGER, REAL or NUMERIC affinity
    bool readOnly = false;  // generated columns and blobs
    std::string shownWhenReadOnly;
    FieldState state = FieldState::Text;
    TextBuffer input;
    FieldState originalState = FieldState::Text;
    std::string originalText;

    bool changed() const {
        return state != originalState || (state == FieldState::Text && input.text != originalText);
    }
};

// Shows every column of a row in a dialog. `save` returns an empty string on
// success or a message to show while the dialog stays open. Returns true once
// saved.
bool rowDialog(Tui& t, const std::string& title, std::vector<FormField>& fields, bool inserting,
               const std::function<std::string(std::vector<FormField>&)>& save);

// ---- data grid -------------------------------------------------------------

struct Grid {
    int row = 0;
    int col = 0;
    int top = 0;
    int left = 0;
    int pageRows = 1;

    void reset() { row = col = top = left = 0; }
    // Movement keys only; true when consumed.
    bool handle(const KeyEvent& k, int nRows, int nCols);
    void draw(Tui& t, const Rect& r, const std::vector<std::string>& columns,
              const std::vector<std::vector<Value>>& rows, bool focused, int firstRowNumber = 1,
              int sortCol = -1, bool sortDesc = false);
};
