#include "AiPanel.h"
#include "Touch.h"

using namespace juce;
using namespace nd;
using Said = ai::Assistant::Line;

/** What was said and done, below each other. */
class AiPanel::Lines : public Component
{
public:
    explicit Lines (Session& s) : session (s) {}

    void rebuild (int width)
    {
        items.clear();
        int y = 10;
        for (auto& l : session.assistant().lines())
        {
            Item i;
            i.line = l;
            const bool small = l.kind == Said::Kind::done || l.kind == Said::Kind::failed;
            const auto colour = l.kind == Said::Kind::person ? look::text : l.kind == Said::Kind::answer ? look::text : l.kind == Said::Kind::problem ? look::warn : look::dim;
            AttributedString s;
            s.append (l.text, look::font (small ? 11.5f : 13.0f, false), colour);
            s.setLineSpacing (2);
            s.setWordWrap (AttributedString::byWord);
            const auto left = l.kind == Said::Kind::person ? 26 : small ? 30 : 14;
            i.layout.createLayout (s, (float) (width - left - 18));
            if (l.kind == Said::Kind::person)
                y += 8;
            i.area = { left, y, width - left - 18, (int) std::ceil (i.layout.getHeight()) + 2 };
            y = i.area.getBottom() + (small ? 4 : 8);
            if (l.help != Said::Help::none)
            {
                i.button = { 14, y, jmin (width - 28, 220), 24 };
                y += 34;
            }
            if (l.kind == Said::Kind::person)
                y += 4;
            items.push_back (std::move (i));
        }
        setSize (width, items.empty() ? 220 : y + 8);
        repaint();
    }

    void paint (Graphics& g) override
    {
        if (items.empty())
        {
            g.setColour (look::dim);
            g.setFont (look::font (12, false));
            g.drawFittedText (String (CharPointer_UTF8 ("Say or write what should happen, in your own words:\n\n\xe2\x80\x9cTurn the vocals down by 3 dB\xe2\x80\x9d\n\xe2\x80\x9cMake a reverb bus and send all guitars to it\xe2\x80\x9d\n\xe2\x80\x9cLoop bars 9 to 17 and play\xe2\x80\x9d\n\xe2\x80\x9cWhere is the wave zoom?\xe2\x80\x9d\n\nIt asks first if something can't be undone.")),
                              getLocalBounds().reduced (24, 20).withHeight (190), Justification::topLeft, 12);
            return;
        }
        for (auto& i : items)
        {
            const auto a = i.area.toFloat();
            if (i.line.kind == Said::Kind::person)
                look::drawPanel (g, a.expanded (10, 6), look::raised);
            else if (i.line.kind == Said::Kind::done || i.line.kind == Said::Kind::failed)
            {
                g.setColour (i.line.kind == Said::Kind::done ? look::good : look::red);
                g.fillEllipse (17, a.getY() + 5, 5, 5);
            }
            i.layout.draw (g, a);
            if (! i.button.isEmpty())
            {
                look::drawPanel (g, i.button.toFloat(), look::control);
                g.setColour (look::lit);
                g.setFont (look::font (11));
                g.drawText (i.line.help == Said::Help::startServer ? "START LM STUDIO" : i.line.help == Said::Help::moreRoom ? "GIVE THE MODEL MORE ROOM" : "DOWNLOAD, " + String (ai::Speech::megabytes) + " MB",
                            i.button, Justification::centred);
            }
        }
    }

    void mouseMove (const MouseEvent& e) override       { setMouseCursor (buttonAt (e.getPosition()) != nullptr ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor); }

    void mouseUp (const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            for (auto& i : items)
                if (e.y >= i.area.getY() && e.y < i.area.getBottom())
                {
                    PopupMenu m;
                    m.addItem ("Copy text", [text = i.line.text] { SystemClipboard::copyTextToClipboard (text); });
                    m.showMenuAsync (touch::menuHere());
                }
            return;
        }
        if (auto* i = buttonAt (e.getPosition()))
        {
            const auto help = i->line.help;
            session.assistant().help (help);
            if (help == Said::Help::speechModel)
                session.speech().download();
        }
    }

private:
    struct Item
    {
        Said line;
        TextLayout layout;
        Rectangle<int> area, button;
    };
    Session& session;
    std::vector<Item> items;

    const Item* buttonAt (Point<int> p) const
    {
        for (auto& i : items)
            if (i.button.contains (p))
                return &i;
        return nullptr;
    }
};

namespace { String sourceOf (const ai::Assistant& a) { return a.settings().address + "\n" + a.settings().key; } }

//==============================================================================
AiPanel::AiPanel (Session& s, std::function<void()> showDevices) : session (s), lines (std::make_unique<Lines> (s))
{
    viewport.setViewedComponent (lines.get(), false);
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    for (auto* c : std::initializer_list<Component*> { &model, &devices, &forget, &viewport, &input, &talk, &send })
        addAndMakeVisible (c);

    model.onClick = [this] { showMenu(); };
    devices.onClick = std::move (showDevices);
    forget.onClick = [this] { session.stopTalking(); session.assistant().forget(); };
    talk.onClick = [this] { session.talkToAssistant(); };

    input.setMultiLine (true);
    input.setReturnKeyStartsNewLine (true);
    input.setFont (look::font (13, false));
    input.setTextToShowWhenEmpty ("What should I do?", look::faint);
    input.setColour (TextEditor::backgroundColourId, look::control);
    input.setColour (TextEditor::outlineColourId, look::outline);
    input.setColour (TextEditor::focusedOutlineColourId, look::lit);
    input.setIndents (8, 7);
    input.setInputRestrictions (2000);
    input.onEscapeKey = [this]
    {
        if (session.isTalking())                    session.stopTalking();
        else if (session.assistant().isBusy())      session.assistant().cancel();
        else if (auto* p = getParentComponent())    p->grabKeyboardFocus();
    };
    input.onSend = [this]
    {
        if (session.assistant().isBusy() || input.getText().trim().isEmpty())
            return;
        session.stopTalking();
        session.assistant().ask (input.getText());
        input.clear();
    };
    send.onClick = [this]
    {
        if (session.assistant().isBusy())   session.assistant().cancel();
        else                                input.onSend();
        input.grabKeyboardFocus();
    };

    session.addChangeListener (this);
    session.assistant().addChangeListener (this);
    session.speech().addChangeListener (this);
    startTimerHz (15);
    refresh();
}

AiPanel::~AiPanel()
{
    session.stopTalking();
    session.speech().removeChangeListener (this);
    session.assistant().removeChangeListener (this);
    session.removeChangeListener (this);
}

void AiPanel::resized()
{
    auto r = getLocalBounds();
    auto row = r.removeFromTop (34).reduced (13, 4);
    model.setBounds (row.removeFromLeft (70));
    row.removeFromLeft (6);
    devices.setBounds (row.removeFromLeft (76));
    forget.setBounds (row.removeFromRight (60));
    auto bottom = r.removeFromBottom (72).reduced (9, 8);
    auto right = bottom.removeFromRight (52);
    send.setBounds (right.removeFromBottom (26));
    right.removeFromBottom (4);
    talk.setBounds (right.removeFromBottom (26));
    bottom.removeFromRight (6);
    input.setBounds (bottom);
    r.removeFromBottom (22);        // what is going on
    r.removeFromTop (4);
    viewport.setBounds (r);
    refresh();
}

void AiPanel::paint (Graphics& g)
{
    g.setColour (look::outline);
    g.drawHorizontalLine (viewport.getY() - 1, 0, (float) getWidth());

    const auto& speech = session.speech();
    auto r = Rectangle<int> (14, viewport.getBottom(), getWidth() - 28, 20);
    String text;
    auto colour = look::lit;
    if (session.isTalking())
    {
        text = "I AM LISTENING";
        colour = look::red;
        const auto level = jlimit (0.0f, 1.0f, std::sqrt (session.loudnessOfTalk()) * 1.6f);
        const auto bar = r.removeFromRight (120).withSizeKeepingCentre (120, 4).toFloat();
        g.setColour (look::control);
        g.fillRoundedRectangle (bar, look::corner);
        g.setColour (look::red);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * level), look::corner);
    }
    else if (speech.isRecognising())            text = "UNDERSTANDING";
    else if (session.assistant().isBusy())      text = session.assistant().status();
    else if (speech.isDownloading())            text = "DOWNLOADING THE SPEECH MODEL  " + String (roundToInt (speech.progress() * 100)) + "%";
    if (text.isEmpty())
    {
        // which one it is, as far as it is known
        const auto& a = session.assistant();
        if (const auto name = a.currentModel(); name.isNotEmpty())
        {
            g.setColour (look::faint);
            g.setFont (look::font (10));
            g.drawText (name.fromLastOccurrenceOf ("/", false, false).toUpperCase() + (a.isStrong() ? ",  STRONG" : ",  SIMPLE"), r, Justification::centredLeft);
        }
        return;
    }
    g.setColour (colour);
    g.setFont (look::font (10));
    g.drawText (text + String::repeatedString (".", dots / 5), r, Justification::centredLeft);
}

void AiPanel::timerCallback()
{
    dots = (dots + 1) % 20;
    if (! isShowing())
        return;
    repaint (0, viewport.getBottom(), getWidth(), 22);
    // what is on this computer is asked before somebody wants the menu
    if (auto& a = session.assistant(); ! a.isBusy() && a.isOnThisComputer() && modelsOf != sourceOf (a))
        lookForModels();
    renewMenu();
}

void AiPanel::refresh()
{
    const auto& a = session.assistant();
    send.setButtonText (a.isBusy() ? "STOP" : "SEND");
    talk.setToggleState (session.isTalking(), dontSendNotification);
    talk.setEnabled (! a.isBusy() && ! session.speech().isRecognising());
    if (const auto e = session.speech().error(); e.isNotEmpty())
        talk.setTooltip (e);
    if (viewport.getWidth() > 0)
    {
        lines->rebuild (viewport.getWidth() - viewport.getScrollBarThickness());
        // stays where it is while somebody reads further up
        const auto count = a.lines().size();
        if (count != shown || viewport.getViewPositionY() + viewport.getViewHeight() >= lines->getHeight() - 90)
            viewport.setViewPosition (0, jmax (0, lines->getHeight() - viewport.getViewHeight()));
        shown = count;
    }
    repaint();
}

//==============================================================================
void AiPanel::showMenu()
{
    if (session.assistant().isBusy())
        return;
    lookForModels();
    openMenu();             // with what is known. It does not wait for the server
}

void AiPanel::lookForModels()
{
    auto& a = session.assistant();
    if (const auto source = sourceOf (a); modelsOf != source)
    {
        modelsOf = source;
        models.clear();
        currentModel.clear();
    }
    looking = true;
    a.findModels ([safe = SafePointer<AiPanel> (this)] (StringArray names, String current)
    {
        if (safe == nullptr)
            return;
        safe->looking = false;
        safe->menuOld = safe->menuOpen && (names != safe->models || current != safe->currentModel || names.isEmpty());
        safe->models = names;
        safe->currentModel = current;
    });
}

/** An open menu can't be changed, so it is opened once more. Not while somebody is in one of its submenus or on the way to a line. */
void AiPanel::renewMenu()
{
    const auto now = Desktop::getMousePosition();
    still = now == mouse ? still + 1 : 0;
    mouse = now;
    if (! menuOpen || ! menuOld || still < 6)
        return;
    int windows = 0;
    for (int i = Desktop::getInstance().getNumComponents(); --i >= 0;)
        windows += Desktop::getInstance().getComponent (i)->getName() == "menu" ? 1 : 0;
    if (windows > 1)
        return;
    menuOld = false;
    again = true;
    PopupMenu::dismissAllActiveMenus();
}

void AiPanel::openMenu()
{
    PopupMenu m;
    const bool coder = session.assistant().usesClaudeCode();
    m.addSectionHeader (models.isEmpty() && looking ? "Looking for the models..." : models.isEmpty() ? "No model found. Is LM Studio running, with its server on?" : "Model");
    const auto now = session.assistant().settings();
    if (! models.isEmpty())
        m.addItem (coder ? "The usual one" : "The one that is loaded", true, now.model.isEmpty(), [this, now] { auto s = now; s.model.clear(); session.setAssistant (s); });
    for (int i = 0; i < jmin (40, models.size()); ++i)
        m.addItem (models[i] + (now.model.isEmpty() && ! coder && models[i] == currentModel ? "   (loaded)" : ""), true, models[i] == now.model,
                   [this, now, name = models[i]] { auto s = now; s.model = name; session.setAssistant (s); });
    m.addSeparator();
    using Settings = ai::Assistant::Settings;
    PopupMenu where;
    for (auto& [name, address] : std::initializer_list<std::pair<const char*, const char*>> { { "LM Studio on this computer", ai::Assistant::usualAddress }, { "ChatGPT (OpenAI)...", "https://api.openai.com" },
                                                                                               { "Claude (Anthropic)...", "https://api.anthropic.com" } })
        where.addItem (name, true, now.address == address, [safe = SafePointer<AiPanel> (this), a = String (address), now]
        {
            if (safe == nullptr || now.address == a)
            {
                if (safe != nullptr && a.startsWith ("https"))
                    safe->askForAddress (a);
                return;
            }
            if (a.startsWith ("https"))
                return safe->askForAddress (a);
            auto s = now;
            s.address = a;
            s.key.clear();
            s.model.clear();
            safe->session.setAssistant (s);
            safe->session.assistant().lookAtClaudeCode();
        });
    where.addItem ("Address and key...", [safe = SafePointer<AiPanel> (this), now, coder] { if (safe != nullptr) safe->askForAddress (coder ? String (ai::Assistant::usualAddress) : now.address); });
    m.addSubMenu ("Where it runs", where);
    PopupMenu own;
    own.addItem ("With your own subscription (Claude Code)", true, coder, [this, now, coder]
    {
        if (coder)
            return;
        auto s = now;
        s.address = ai::Assistant::claudeCode;
        s.key.clear();
        s.model.clear();
        session.setAssistant (s);
        session.assistant().lookAtClaudeCode();
    });
    own.addItem ("Sign in...", coder, false, [this] { session.assistant().help (ai::Assistant::Line::Help::openClaudeCode); });
    m.addSubMenu ("Use Claude on your computer", own, true, nullptr, coder);

    const auto choose = [this, now] (Settings::Level l) { return [this, now, l] { auto s = now; s.level = l; session.setAssistant (s); }; };
    PopupMenu levels;
    auto& helper = session.assistant();
    const auto known = helper.currentModel().isNotEmpty() || currentModel.isNotEmpty();
    const auto found = ! known ? String() : ai::isStrong (helper.currentModel().isNotEmpty() ? helper.currentModel() : currentModel, 0) ? String ("  (strong)") : String ("  (simple)");
    levels.addItem ("Find out by itself" + found, true, now.level == Settings::Level::automatic, choose (Settings::Level::automatic));
    levels.addItem ("Strong: remembers everything, plans, may ask", true, now.level == Settings::Level::strong, choose (Settings::Level::strong));
    levels.addItem ("Simple: short steps, only the last requests", true, now.level == Settings::Level::weak, choose (Settings::Level::weak));
    m.addSubMenu ("How good the model is", levels, ! coder);
    // on this computer nothing leaves it
    m.addItem ("Other projects and their chats", ! helper.isOnThisComputer(), helper.isOnThisComputer() || now.otherProjects,
               [this, now] { auto s = now; s.otherProjects = ! s.otherProjects; session.setAssistant (s); });
    PopupMenu languages;
    const auto chosen = session.spokenLanguage();
    for (auto& [code, name] : std::initializer_list<std::pair<const char*, const char*>> { { "ru", "Russian" }, { "en", "English" }, { "de", "German" }, { "uk", "Ukrainian" }, { "any", "Any language (slower)" } })
        languages.addItem (name, true, chosen == code || (chosen.isEmpty() && String (code) == "any"), [this, c = String (code)] { session.setPreference ("aiLanguage", c); });
    m.addSubMenu ("I speak", languages);
    // the other way round: they bring their own model
    PopupMenu others;
    others.addItem ("Allow them to control TORCH", true, session.hasOutsideHelp(), [this] { session.setOutsideHelp (! session.hasOutsideHelp()); });
    others.addItem ("Copy the command for Claude Code (contains the key)", session.hasOutsideHelp(), false, [this] { SystemClipboard::copyTextToClipboard (session.outsideHelpText()); });
    others.addItem ("Make a new key, the old one stops working", session.hasOutsideHelp(), false, [this] { session.renewOutsideKey(); });
    m.addSubMenu ("Other programs on this computer (MCP)", others);
    menuOpen = true;
    menuOld = again = false;
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (model), [safe = SafePointer<AiPanel> (this), number = ++menus] (int result)
    {
        if (safe == nullptr || safe->menus != number)
            return;
        safe->menuOpen = false;
        if (result == 0 && std::exchange (safe->again, false) && safe->isShowing() && ! safe->session.assistant().isBusy())
            safe->openMenu();
    });
}

void AiPanel::askForAddress (const String& address)
{
    const auto now = session.assistant().settings();
    const bool same = address == now.address;
    auto* w = new AlertWindow ("Where the neural network runs", "LM Studio on this computer: " + String (ai::Assistant::usualAddress) + "\nChatGPT: https://api.openai.com, Claude: https://api.anthropic.com. They need a key for their API, which is paid for by use; a subscription does not include it. Other servers that are compatible with OpenAI work too.\nThe song's names and settings and the chat with the assistant are sent there, but no sound. The key stays on this computer.", MessageBoxIconType::NoIcon);
    w->addTextEditor ("address", address, "Address");
    w->addTextEditor ("key", same ? now.key : String(), "Key, if it wants one", true);
    w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
    w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
    w->enterModalState (true, ModalCallbackFunction::create ([w, now, safe = SafePointer<AiPanel> (this)] (int result)
    {
        if (result != 1 || safe == nullptr)
            return;
        auto s = now;
        s.address = w->getTextEditorContents ("address").trim();
        s.key = w->getTextEditorContents ("key").trim();
        if (s.address != now.address)
        {
            s.model.clear();
            // a key is not shown to somebody else
            if (s.key == now.key)
                s.key.clear();
        }
        safe->session.setAssistant (s);
    }), true);
}
