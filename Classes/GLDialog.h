//
//  GLDialog.h
//  Eden
//
//  A centred modal in the widget kit (Classes/GLWidgets.h): a light beveled window with a title, an optional
//  wrapped body and large buttons. The last button is the safe one ("Cancel"): grey, and what Escape picks.
//
//  Not a general modal stack: one dialog at a time, a C-function callback. The callback fires
//  AFTER the dialog closes and MAY call show() again (the native world-type -> world-height flow
//  chains two dialogs this way).
//
#ifndef Eden_GLDialog_h
#define Eden_GLDialog_h

#include "GLWidgets.h"
#include <deque>
#include <vector>

#define GLDIALOG_MAX_BUTTONS 8   // 8 since the Debug menu (four rows)

class GLDialog {
public:
    static GLDialog* getDialog();
    static bool active();

    // `buttons` is an array of `n` (1..GLDIALOG_MAX_BUTTONS) NUL-terminated ASCII strings. Where each is
    // drawn: one fills the width; two sit side by side, the LAST on the left; three or more stack top to
    // bottom, or make two columns (an odd last one spanning both) when a stack would not fit.
    // `body` may be NULL — one or two plain sentences explaining the choice, wrapped to the panel.
    // `cb` is invoked once, with the chosen button index [0, n), after the dialog has closed.
    static void show(const char* title, const char* body,
                     const char* const* buttons, int n, void (*cb)(int chosen));

    // N.4.5: the same dialog with a GLW::TextField between the body and the buttons, focused on
    // show (on iOS that raises the system keyboard). Return chooses button 0, Escape the LAST
    // button — so pass the confirm first and "Cancel" last, which the grid already wants. `cb`
    // gets the chosen index and the field's UTF-8 text (valid only during the call). Check
    // textEntryAvailable() first: on a host without text input the caller should not offer the action.
    // `lines` > 1 (D.4b) makes the field multi-line: it wraps, shows that many lines, and scrolls
    // with the caret -- for texts longer than a line (a sign's 95 bytes, a script's 511).
    static void prompt(const char* title, const char* body, const char* initialText, int maxBytes,
                       const char* const* buttons, int n, void (*cb)(int chosen, const char* text),
                       int lines = 1);
    // UX.4: call right after show()/prompt(): button j draws with the danger tone (a destructive choice).
    static void setDanger(int j);
    static bool textEntryAvailable();
    // PAD.12: call right after show(): a two-column list of controller buttons between the title and the buttons,
    // filled down the left column first. `code2` draws a second picture (LB RB); -1 = none, or unbound.
    struct PadLine { int code, code2; const char* text; };
    static void setPadList(const std::vector<PadLine>& lines);
    // MPR.3: call right after prompt(): "used/max" bytes at the title's right, following the field.
    static void setCounter();
    static const char* bodyText();      // the body as given (the harness)
    static const char* counterText();   // what it reads now ("" = none; the harness)
    // MP.6: call right after prompt() for a password -- the field draws bullets and raises the
    // secure keyboard (GLW::TextField::setSecure). Cleared when the dialog closes.
    static void setPromptSecure(bool on);
    // The open prompt's field (the harness: its shownText() must never hold the password), or NULL.
    static const GLW::TextField* promptField();
    // Closes whatever is up WITHOUT calling its callback — the harness's way out of a modal
    // (--shot), and the answer to "the screen under the dialog went away". Not a "Cancel":
    // a caller that needs its cancel branch to run must pick the button instead.
    static void dismiss();
    // Stage 5.6: where button j is (point space, y up) while a dialog is up — so a harness taps the
    // real button instead of assuming the grid. False when no dialog is up or j is out of range.
    static bool buttonRect(int j, CGRect* r);
    // UX.9: Escape over an open dialog = its last button (Cancel / Keep editing; a prompt's field does this itself).
    // True if a dialog was up and took it.
    static bool escape();

    // K.7-1b (V11, finding C-7): a mod's dialog. Call right after show()/prompt(). `token` > 0 owns the dialog;
    // `footer` is the muted "Mod: <pack>" line; `link` != NULL adds the footer link (a control OUTSIDE the button
    // grid, so Escape still picks the script's own last button). `onEnd(token, why)` runs, once, when the dialog
    // ends WITHOUT one of its buttons: END_REPLACED (a show()/prompt() over it, or dismiss()) or END_LINK (the
    // link was tapped; the dialog has closed). It must not run script code. A button choice does not call it.
    enum { END_REPLACED = 1, END_LINK = 2 };
    static void setOwner(int token, const char* footer, const char* link, void (*onEnd)(int token, int why));
    static int  ownerToken();                       // 0 = no dialog, or an engine dialog
    static bool footerLinkRect(CGRect* r);          // where the footer link is (the harness taps it); false = none
    static bool testNoClamp;                        // mutation (--lua-mutate=dialognoclamp): no body clamp (C-8)

    void update(float etime);
    void render();

private:
    GLDialog();
    void reset();
    void layout();
    float m_layoutY;                                // menuRect()'s bottom then: a controller's hint bar moves it
    float m_layoutU;                                // osPt(1) the last layout ran at: a menu scale change re-lays out
    void choose(int j);
    void endOwned(int why);

    bool  m_active;
    void (*m_cb)(int);
    void (*m_promptCb)(int, const char*);
    bool  m_hasField;
    GLW::TextField m_field;
    int   m_nButtons;
    int   m_touchSlot;                 // Input touch index we claimed, or -1

    std::string m_titleText, m_bodyText;
    GLW::Label  m_title;
    GLW::Label  m_body;
    GLW::Button m_btn[GLDIALOG_MAX_BUTTONS];
    CGRect      m_panel;
    float       m_titleTop, m_bodyTop; // point-space y of each block's top edge
    int         m_owner;                           // K.7-1b: a mod dialog's token (0 = none)
    void      (*m_onEnd)(int, int);
    std::string m_footerText, m_linkText, m_bodyShown;
    GLW::Label  m_footer;
    int         m_maxBytes;    // the prompt's
    int         m_counted;     // bytes `m_counter` shows; -1: no counter
    std::string m_counterText;
    GLW::Label  m_counter;
    void updateCounter();
    struct PadRow { int code, code2; std::string text; GLW::Label label, none; };   // none: a button with no picture
    std::deque<PadRow> m_pad;             // a Label does not move
    float m_padTop = 0, m_padRowH = 0, m_padColW = 0, m_padGlyphW = 0;
    GLW::Button m_link;
    bool        m_hasLink;
    float       m_footerTop;
};

#endif
