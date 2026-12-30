#include "ChatPanel.h"
#include "Gif.h"
#include "Mixer.h"
#include "Outside.h"
#include "Touch.h"

using namespace juce;
using namespace nd;

namespace
{
const StringArray pictures { "png", "jpg", "jpeg", "gif", "bmp", "webp", "heic" };
constexpr int64 largestPicture = 40 << 20;

String typingText (int people)         { return people == 1 ? "is typing..." : "are typing..."; }
bool isPicture (const String& file)     { return pictures.contains (file.fromLastOccurrenceOf (".", false, false)); }
}

/** All messages below each other. */
class ChatPanel::Messages : public Component, public SettableTooltipClient, private Timer
{
public:
    explicit Messages (Session& s) : session (s) {}
    ~Messages() override        { loader.removeAllJobs (true, 10000); }

    /** True if something was added at the end. */
    bool rebuild (int newWidth)
    {
        const auto& all = session.client().chat();
        const auto last = all.empty() ? String() : all.back().id;
        const bool added = last != lastId;
        lastId = last;

        items.clear();
        int y = 10;
        String from, day;
        int64 before = 0;
        for (auto& m : all)
        {
            Item i;
            i.message = m;
            i.mine = m.from == session.client().userName();
            const Time time (m.time);
            if (const auto d = m.time != 0 ? time.toString (true, false) : day; d != day)
            {
                i.day = d == Time::getCurrentTime().toString (true, false) ? "TODAY" : d.toUpperCase();
                day = d;
                from = {};
                y += 6;
                i.dayY = y;
                y += 20;
            }
            // several in a row share one name
            i.named = m.from != from || m.time - before > 5 * 60 * 1000;
            from = m.from;
            before = m.time;
            y += i.named ? 8 : 0;
            i.top = y;
            if (i.named)
                y += 18;
            if (m.text.isNotEmpty())
            {
                // the history can be long, and this is done often
                auto& l = layouts[m.id];
                if (l.text == nullptr || l.width != newWidth || l.waiting != (m.time == 0))
                {
                    AttributedString s;
                    if (m.to.isNotEmpty())
                        s.append (m.to, look::font (11.5f), look::person (m.to));
                    s.append (m.text.substring (m.to.length()), look::font (13, false), m.time == 0 ? look::faint : look::text);
                    s.setLineSpacing (2);
                    s.setWordWrap (AttributedString::byWord);
                    l = { std::make_shared<TextLayout>(), newWidth, m.time == 0 };
                    l.text->createLayout (s, (float) newWidth - 28);
                }
                i.text = l.text;
                i.textY = y;
                y += (int) std::ceil (i.text->getHeight()) + 4;
            }
            if (m.file.isNotEmpty())
            {
                i.box = { 14, y, newWidth - 28, 46 };
                if (isPicture (m.file))
                    if (const auto p = picture (m.file); p.isValid())
                    {
                        const auto scale = jmin (1.0f, (float) (newWidth - 28) / (float) p.getWidth(), 260.0f / (float) p.getHeight());
                        i.box.setSize (jmax (24, roundToInt ((float) p.getWidth() * scale)), jmax (24, roundToInt ((float) p.getHeight() * scale)));
                        i.picture = p;
                    }
                y = i.box.getBottom() + 6;
            }
            i.bottom = y;
            items.push_back (std::move (i));
        }
        setSize (newWidth, y + 8);
        repaint();
        if (std::any_of (gifs.begin(), gifs.end(), [] (auto& g) { return g.second.gif->moves(); }))
            startTimerHz (50);
        return added;
    }

    std::function<void (const File&, Point<int>, bool)> onCarry;
    std::function<void (const String& name)> onAddress;

    void paint (Graphics& g) override
    {
        if (items.empty())
        {
            g.setColour (look::faint);
            g.setFont (look::font (11));
            g.drawFittedText ("WRITE SOMETHING, OR DROP A PICTURE OR A VIDEO HERE", getLocalBounds().reduced (40, 0).withHeight (120), Justification::centred, 3);
            return;
        }
        const auto clip = g.getClipBounds();
        for (auto& i : items)
        {
            if (i.bottom < clip.getY() || (i.day.isNotEmpty() ? i.dayY : i.top) > clip.getBottom())
                continue;
            if (i.day.isNotEmpty())
            {
                g.setColour (look::faint);
                g.setFont (look::font (9.5f));
                g.drawText (i.day, 0, i.dayY, getWidth(), 14, Justification::centred);
            }
            if (i.named)
            {
                g.setColour (look::person (i.message.from));
                g.setFont (look::font (11.5f));
                const auto w = widthOf (i.message.from);
                g.drawText (i.message.from, 14, i.top, w, 16, Justification::centredLeft);
                g.setColour (look::dim);
                g.setFont (look::font (9.5f, false));
                g.drawText (i.message.time != 0 ? Time (i.message.time).toString (false, true, false, true) : String ("waiting"), 14 + w, i.top, 80, 16, Justification::centredLeft);
            }
            if (i.message.text.isNotEmpty())
                i.text->draw (g, Rectangle<float> (14, (float) i.textY, (float) getWidth() - 28, i.text->getHeight() + 2));
            if (i.picture.isValid())
            {
                Graphics::ScopedSaveState state (g);
                Path p;
                p.addRoundedRectangle (i.box.toFloat(), look::corner);
                g.reduceClipRegion (p);
                g.drawImage (i.picture, i.box.toFloat());
            }
            else if (! i.box.isEmpty())
                paintFile (g, i);
        }
    }

    void mouseMove (const MouseEvent& e) override
    {
        auto* i = at (e.getPosition());
        setMouseCursor (i != nullptr ? MouseCursor::PointingHandCursor : MouseCursor::NormalCursor);
        look::tellsMore (*this);
        setTooltip (nameAt (e.getPosition()).isNotEmpty() ? String ("Right click: write to this person") : i == nullptr ? String() : i->message.file.isEmpty() ? linkIn (i->message.text)
                                 : isSound (i->message.file) ? "Drag it onto a track. A click opens it" : "Opens it. Right-click for more");
    }

    void mouseDown (const MouseEvent& e) override
    {
        carried = File();
        if (auto* i = at (e.getPosition()); i != nullptr && e.mods.isLeftButtonDown() && isSound (i->message.file) && session.client().chatFiles().isHere (i->message.file))
            carried = session.client().chatFiles().fileFor (i->message.file);
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (carried == File() || ! e.mouseWasDraggedSinceMouseDown())
            return;
        setMouseCursor (MouseCursor::CopyingCursor);
        onCarry (carried, e.getScreenPosition(), false);
    }

    void mouseUp (const MouseEvent& e) override
    {
        if (const auto file = std::exchange (carried, File()); file != File() && e.mouseWasDraggedSinceMouseDown())
        {
            setMouseCursor (MouseCursor::NormalCursor);
            return onCarry (file, e.getScreenPosition(), true);
        }
        auto* i = at (e.getPosition());
        if (e.mods.isPopupMenu())
        {
            if (const auto name = nameAt (e.getPosition()); name.isNotEmpty())
                return onAddress (name);
            return showMenu (e.getPosition());
        }
        if (i == nullptr || e.mouseWasDraggedSinceMouseDown())
            return;
        if (i->message.file.isEmpty())
            URL (linkIn (i->message.text)).launchInDefaultBrowser();
        else
            open (i->message);
    }

private:
    struct Item
    {
        Client::ChatMessage message;
        bool mine = false, named = false;
        String day;
        int dayY = 0, top = 0, textY = 0, bottom = 0;
        std::shared_ptr<TextLayout> text;
        Rectangle<int> box;
        Image picture;
    };

    Session& session;
    std::vector<Item> items;
    struct Laid
    {
        std::shared_ptr<TextLayout> text;
        int width = 0;
        bool waiting = false;
    };
    std::map<String, Laid> layouts;             // by message
    String lastId;
    std::map<String, Image> loaded;             // small ones, by file. Not valid: cannot be read or still loading
    struct Playing
    {
        std::shared_ptr<Gif> gif;
        double due = 0;
    };
    std::map<String, Playing> gifs;             // their pictures are in "loaded" too
    File carried;
    ThreadPool loader { ThreadPoolOptions().withThreadName ("Torch pictures").withNumberOfThreads (1) };

    static bool isSound (const String& file)    { return Session::canImport (File::createFileWithoutCheckingPath (file)); }

    /** Those that can be seen move on. */
    void timerCallback() override
    {
        auto* view = findParentComponentOfClass<Viewport>();
        if (view == nullptr || ! isShowing())
            return;
        const auto now = Time::getMillisecondCounterHiRes();
        const auto seen = view->getViewArea();
        std::set<String> moved;
        for (auto& i : items)
        {
            const auto g = gifs.find (i.message.file);
            if (g == gifs.end() || ! g->second.gif->moves() || ! i.box.intersects (seen))
                continue;
            auto& [gif, due] = g->second;
            if (now >= due && moved.insert (g->first).second)
            {
                gif->next();
                due = jmax (due + gif->delay(), now);
            }
            if (moved.count (g->first) != 0)
                repaint (i.box);
        }
    }

    static String linkIn (const String& text)
    {
        for (auto& word : StringArray::fromTokens (text, " \n\t", {}))
            if (word.startsWithIgnoreCase ("https://") || word.startsWithIgnoreCase ("http://"))
                return word;
        return {};
    }

    const Item* itemAt (Point<int> p) const
    {
        for (auto& i : items)
            if (p.y >= i.top && p.y < i.bottom)
                return &i;
        return nullptr;
    }

    static int widthOf (const String& name)     { return (int) GlyphArrangement::getStringWidth (look::font (11.5f), name) + 8; }

    String nameAt (Point<int> p) const
    {
        for (auto& i : items)
            if (i.named && Rectangle<int> (14, i.top, widthOf (i.message.from), 16).contains (p))
                return i.message.from;
        return {};
    }

    /** Only what can be clicked. */
    const Item* at (Point<int> p) const
    {
        auto* i = itemAt (p);
        if (i == nullptr)
            return nullptr;
        if (i->box.contains (p))
            return i;
        return i->message.file.isEmpty() && p.y >= i->textY && linkIn (i->message.text).isNotEmpty() ? i : nullptr;
    }

    Image picture (const String& name)
    {
        if (const auto i = loaded.find (name); i != loaded.end())
            return i->second;
        auto& files = session.client().chatFiles();
        const auto file = files.fileFor (name);
        if (! files.isHere (name) || file.getSize() > largestPicture)
            return {};
        loaded[name] = {};
        loader.addJob ([file, name, safe = SafePointer<Messages> (this)]
        {
            if (file.hasFileExtension ("gif"))
                if (MemoryBlock data; file.loadFileAsData (data))
                    if (const auto gif = std::make_shared<Gif> (std::move (data)); gif->isValid())
                    {
                        MessageManager::callAsync ([safe, name, gif]
                        {
                            if (safe == nullptr)
                                return;
                            safe->gifs[name] = { gif, Time::getMillisecondCounterHiRes() + gif->delay() };
                            safe->loaded[name] = gif->picture();
                            safe->session.sendChangeMessage();
                        });
                        return;
                    }
            auto image = loadPicture (file);
            // twice the size shown is enough for every screen
            if (const auto scale = jmin (640.0 / jmax (1, image.getWidth()), 520.0 / jmax (1, image.getHeight())); image.isValid() && scale < 1)
                image = image.rescaled (jmax (1, roundToInt (image.getWidth() * scale)), jmax (1, roundToInt (image.getHeight() * scale)), Graphics::highResamplingQuality);
            MessageManager::callAsync ([safe, name, image]
            {
                if (safe == nullptr || ! image.isValid())
                    return;
                safe->loaded[name] = image;
                safe->session.sendChangeMessage();
            });
        });
        return {};
    }

    void paintFile (Graphics& g, const Item& i) const
    {
        const bool here = session.client().chatFiles().isHere (i.message.file);
        const auto ext = i.message.file.fromLastOccurrenceOf (".", false, false).toUpperCase();
        const bool video = StringArray { "MP4", "MOV", "M4V", "MKV", "WEBM", "AVI" }.contains (ext);
        look::drawPanel (g, i.box.toFloat(), look::control);
        const auto icon = i.box.withWidth (46).reduced (8).toFloat();
        g.setColour (here ? look::lit : look::faint);
        g.fillRoundedRectangle (icon, look::corner);
        g.setColour (look::background);
        if (video)
        {
            Path p;
            p.addTriangle (icon.getX() + 11, icon.getY() + 8, icon.getX() + 11, icon.getBottom() - 8, icon.getRight() - 8, icon.getCentreY());
            g.fillPath (p);
        }
        else
        {
            g.setFont (look::font (9));
            g.drawText (ext, icon, Justification::centred);
        }
        auto r = i.box.withTrimmedLeft (48).withTrimmedRight (8);
        g.setColour (look::text);
        g.setFont (look::font (11.5f));
        g.drawText (i.message.title.isNotEmpty() ? i.message.title : ext, r.removeFromTop (26).withTrimmedTop (6), Justification::centredLeft);
        g.setColour (look::dim);
        g.setFont (look::font (9.5f));
        g.drawText (File::descriptionOfSizeInBytes (i.message.size) + (here ? "" : "   ON ITS WAY..."), r.withTrimmedBottom (4), Justification::centredLeft);
    }

    void open (const Client::ChatMessage& m)
    {
        const auto file = session.client().chatFiles().fileFor (m.file);
        if (! file.existsAsFile())
            return session.showMessage ("THIS FILE IS STILL ON ITS WAY");
        file.startAsProcess();          // the usual program for pictures, videos and so on. Programs can't be sent
    }

    void showMenu (Point<int> p)
    {
        auto* i = itemAt (p);
        if (i == nullptr)
            return;
        PopupMenu m;
        const auto message = i->message;
        if (message.text.isNotEmpty())
            m.addItem ("Copy text", [message] { SystemClipboard::copyTextToClipboard (message.text); });
        if (message.file.isNotEmpty())
        {
            const auto file = session.client().chatFiles().fileFor (message.file);
            const bool here = file.existsAsFile();
            m.addItem ("Open", here, false, [safe = SafePointer<Messages> (this), message] { if (safe != nullptr) safe->open (message); });
            m.addItem ("Save a copy in Downloads", here, false, [&s = session, message, file]
            {
                const auto folder = File::getSpecialLocation (File::userHomeDirectory).getChildFile ("Downloads");
                folder.createDirectory();
                const auto name = File::createLegalFileName (message.title.isNotEmpty() ? message.title : message.file);
                const auto target = folder.getNonexistentChildFile (File::createFileWithoutCheckingPath (name).getFileNameWithoutExtension(), file.getFileExtension(), true);
                s.showMessage (file.copyFileTo (target) ? "SAVED AS " + target.getFileName().toUpperCase() : String ("COULD NOT SAVE IT"));
                if (target.existsAsFile())
                    target.revealToUser();
            });
            if (Session::canImport (file))
                m.addItem ("Put into the project", here, false, [&s = session, file] { s.importFiles ({ file }, {}, s.snap (s.getBeat())); });
        }
        m.showMenuAsync (touch::menuHere());
    }
};

//==============================================================================
ChatPanel::ChatPanel (Session& s, Videos& v, std::function<void()> showDevices, std::function<void()> close) : session (s), videos (v), ai (s, showDevices), messages (std::make_unique<Messages> (s))
{
    viewport.setViewedComponent (messages.get(), false);
    messages->onAddress = [this] (const String& name) { address (name); };
    messages->onCarry = [this] (const File& f, Point<int> mouse, bool drop) { if (onCarry) onCarry (f, mouse, drop); };
    viewport.setScrollBarsShown (true, false);
    viewport.setScrollBarThickness (8);
    for (auto* c : std::initializer_list<Component*> { &voice, &devices, &video, &touch, &hide, &viewport, &input, &attach, &send })
        addAndMakeVisible (c);
    addChildComponent (mic);
    addAndMakeVisible (pages);
    addAndMakeVisible (grip);
    addAndMakeVisible (dock);
    dock.onClick = [this] { if (onDock) onDock(); };
    setDocked (true);
    addChildComponent (ai);
    pages.onChange = [this] (int i) { showAi (i == 1); focusText(); };

    voice.onClick = [this] { session.setVoice (! session.voice().isRunning()); };
    mic.onClick = [this]
    {
        if (auto* l = session.voice().getLink())
            l->setMuted (! l->isMuted());
        refresh();
    };
    devices.onClick = std::move (showDevices);
    hide.onClick = std::move (close);
    video.onClick = [this] { videos.showMenu (video); };
    touch.onClick = [this] { videos.toggleTouch(); };
    videos.setPanel (this);
    videos.onLayout = [this] { resized(); };

    input.setMultiLine (true);
    input.setReturnKeyStartsNewLine (true);
    input.setFont (look::font (13, false));
    input.setTextToShowWhenEmpty ("Message", look::faint);
    input.setColour (TextEditor::backgroundColourId, look::control);
    input.setColour (TextEditor::outlineColourId, look::outline);
    input.setColour (TextEditor::focusedOutlineColourId, look::lit);
    input.setIndents (8, 7);
    input.setInputRestrictions (4000);
    input.onTextChange = [this] { if (input.getText().trim().isNotEmpty()) session.tellTyping(); };
    input.onSend = [this]
    {
        session.say (input.getText(), addressed.isNotEmpty() && input.getText().startsWith (addressed) ? addressed : String());
        input.clear();
        addressed = {};
    };
    input.onPaste = [this]
    {
        const auto what = pasted();
        if (! what.files.isEmpty())             session.sendInChat (what.files);
        else if (what.picture.isValid())        session.sendInChat (what.picture);
        else                                    return false;
        return true;
    };
    input.onEscapeKey = [this] { if (auto* p = getParentComponent()) p->grabKeyboardFocus(); };
    send.onClick = [this] { input.onSend(); input.grabKeyboardFocus(); };
    attach.onClick = [this] { chooseFiles(); };

    clean.onClick = [this] { session.setVoiceClean (! session.isVoiceClean()); };
    addChildComponent (clean);

    session.addChangeListener (this);
    startTimerHz (20);
    showAi (session.preference ("chatPage") == "ai");
}

void ChatPanel::showAi (bool on)
{
    pages.set (on ? 1 : 0);
    session.setPreference ("chatPage", on ? "ai" : "people");
    ai.setVisible (on);
    for (auto* c : std::initializer_list<Component*> { &voice, &devices, &video, &touch, &viewport, &input, &attach, &send })
        c->setVisible (! on);
    mic.setVisible (! on && session.voice().isRunning());
    resized();
}

void ChatPanel::setDocked (bool on)
{
    grip.docked = on;
    dock.setButtonText (on ? "WINDOW" : "DOCK");
    dock.setTooltip (on ? "A window of its own" : "Back into the main window. Closing the window does the same");
    hide.setVisible (on);
    resized();
}

ChatPanel::~ChatPanel()
{
    videos.onLayout = nullptr;
    videos.setPanel (nullptr);
    session.removeChangeListener (this);
}

int ChatPanel::peopleHeight() const     { return 24 * (1 + (int) session.client().getOthers().size()); }

int ChatPanel::videosHeight() const     { return videos.heightFor (getWidth() - 28, getHeight() * 45 / 100); }

String ChatPanel::getTooltip()
{
    // the people stand one below the other, oneself first
    const auto at = getMouseXYRelative();
    if (ai.isVisible() || at.y < firstPerson)
        return {};
    auto& c = session.client();
    const auto row = (at.y - firstPerson) / personHeight - 1;
    const auto& others = c.getOthers();
    const bool host = row < 0 ? c.amHost() : isPositiveAndBelow (row, (int) others.size()) && others[(size_t) row].host;
    return host ? "Host" : String();
}

void ChatPanel::paint (Graphics& g)
{
    g.fillAll (look::panel);
    g.setColour (look::outline);
    g.drawVerticalLine (0, 0, (float) getHeight());
    if (ai.isVisible())
        return;

    auto y = firstPerson;
    const auto person = [&] (const String& name, bool talks)
    {
        g.setColour (look::person (name));
        g.fillEllipse (15, (float) y + 8, 7, 7);
        g.setColour (look::text);
        g.setFont (look::font (12));
        g.drawText (name, 30, y, 150, 24, Justification::centredLeft);
        g.setColour (talks ? look::good : look::faint);
        g.setFont (look::font (9.5f));
        const bool knob = std::any_of (loudness.begin(), loudness.end(), [&] (auto& l) { return l.slider->getY() == y; });
        if (talks && ! knob)
            g.drawText ("IN VOICE", 120, y, getWidth() - 134, 24, Justification::centredRight);
        y += personHeight;
    };
    auto& c = session.client();
    person (c.userName(), session.voice().isRunning());
    for (auto& o : c.getOthers())
        person (o.name, o.voice != 0);

    if (auto* l = session.voice().getLink(); l != nullptr && mic.isVisible())
    {
        const auto level = jlimit (0.0f, 1.0f, std::sqrt (l->getInputLevel()));
        g.setColour (l->isConnected() ? look::good : look::red);
        g.fillRect ((float) mic.getX(), (float) mic.getBottom() + 2, (float) mic.getWidth() * (l->isConnected() ? level : 1.0f), 2.0f);
    }
    g.setColour (look::outline);
    g.drawHorizontalLine (viewport.getY() - 1, 0, (float) getWidth());

    if (const auto names = session.whoTypes(); ! names.isEmpty())
    {
        // above the field, each in their colour
        const auto font = look::font (11, false);
        auto x = 16.0f;
        const auto line = (float) input.getY() - 18;
        g.setFont (font);
        for (int i = 0; i < names.size(); ++i)
        {
            const auto text = names[i] + (i + 1 < names.size() ? ", " : "");
            g.setColour (look::person (names[i]));
            const auto w = GlyphArrangement::getStringWidth (font, text) + 1;
            g.drawText (text, Rectangle<float> (x, line, w, 16), Justification::centredLeft, false);
            x += w;
        }
        g.setColour (look::dim);
        g.drawText (typingText (names.size()), Rectangle<float> (x + 3, line, 140, 16), Justification::centredLeft);
    }

    if (dropping)
    {
        g.setColour (look::lit);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (4), look::corner, 2);
    }
}

/** A slider for everybody whom I can hear, and one for me. */
void ChatPanel::showLoudness()
{
    StringArray wanted;
    std::vector<int> places;
    const bool on = session.voice().isRunning() && ! ai.isVisible();
    if (on)
    {
        wanted.add ({});
        places.push_back (firstPerson);
        int y = firstPerson + personHeight;
        for (auto& o : session.client().getOthers())
        {
            if (o.voice != 0)
            {
                wanted.add (o.name);
                places.push_back (y);
            }
            y += personHeight;
        }
    }
    clean.setVisible (on);
    clean.setBounds (getWidth() - 14 - 92 - 6 - 66, firstPerson + 2, 66, 20);
    clean.setToggleState (session.isVoiceClean(), dontSendNotification);
    const bool same = wanted.size() == (int) loudness.size() && std::equal (loudness.begin(), loudness.end(), wanted.begin(), [] (auto& l, auto& n) { return l.name == n; });
    if (! same)
    {
        loudness.clear();
        for (auto& name : wanted)
        {
            auto s = std::make_unique<Slider> (Slider::LinearHorizontal, Slider::NoTextBox);
            const bool own = name.isEmpty();
            s->setColour (Slider::rotarySliderFillColourId, own ? look::person (session.client().userName()) : look::person (name));
            s->setRange (0, own ? 4 : 2);
            s->setSkewFactorFromMidPoint (own ? 1.0 : 0.999);
            s->setDoubleClickReturnValue (true, 1.0);
            s->setScrollWheelEnabled (false);
            s->setWantsKeyboardFocus (false);
            s->setPopupDisplayEnabled (true, false, nullptr);
            s->textFromValueFunction = [] (double v) { return v < 0.01 ? String ("off") : volumeText (Decibels::gainToDecibels (v)) + " dB"; };
            s->setTooltip (own ? "How loud you are, for everybody. It cannot get too loud. Double-click: as it was" : "How loud " + name + " is, only for you. Double-click: as it was");
            s->setValue (own ? session.ownVoiceGain() : session.voiceGain (name), dontSendNotification);
            s->onValueChange = [this, name, p = s.get()]
            {
                if (name.isEmpty())     session.setOwnVoiceGain ((float) p->getValue());
                else                    session.setVoiceGain (name, (float) p->getValue());
            };
            addAndMakeVisible (*s);
            loudness.push_back ({ name, std::move (s) });
        }
    }
    for (size_t i = 0; i < loudness.size(); ++i)
        loudness[i].slider->setBounds (getWidth() - 14 - 92, places[i], 92, 24);
}

/** The upper part hangs on the upper edge, the messages on the newest one, and the rest on the lower edge. */
var ChatPanel::placeOf (Point<float> p) const
{
    const auto x = p.x / (float) jmax (1, getWidth());
    if (ai.isVisible() && p.y > 34)
        return message ("p", { { "in", "chat" }, { "part", "ai" }, { "x", x }, { "y", (p.y - 34) / (float) jmax (1, getHeight() - 34) } });
    if (ai.isVisible() || p.y < (float) viewport.getY())
        return message ("p", { { "in", "chat" }, { "part", "top" }, { "x", x }, { "y", p.y } });
    if (p.y < (float) viewport.getBottom())
        return message ("p", { { "in", "chat" }, { "part", "messages" }, { "x", x }, { "y", (float) (messages->getHeight() - viewport.getViewPositionY() + viewport.getY()) - p.y } });
    return message ("p", { { "in", "chat" }, { "part", "low" }, { "x", x }, { "y", (float) getHeight() - p.y } });
}

std::optional<Point<float>> ChatPanel::pointFor (const var& v) const
{
    const auto part = v["part"].toString();
    if (v["in"].toString() != "chat" || (part == "ai") != ai.isVisible())
        if (! (ai.isVisible() && part == "top"))
            return {};
    const auto x = jlimit (0.0f, 1.0f, (float) (double) v["x"]) * (float) getWidth(), y = (float) jlimit (-1.0e6, 1.0e6, (double) v["y"]);
    const auto within = [&] (float at, int from, int to) { return at >= (float) from && at <= (float) to ? std::optional (Point<float> (x, at)) : std::nullopt; };
    if (part == "ai")           return within (34 + y * (float) (getHeight() - 34), 34, getHeight());
    if (part == "top")          return within (y, 0, ai.isVisible() ? 34 : viewport.getY());
    if (part == "messages")     return within ((float) (messages->getHeight() - viewport.getViewPositionY() + viewport.getY()) - y, viewport.getY(), viewport.getBottom());
    return within ((float) getHeight() - y, viewport.getBottom(), getHeight());
}

void ChatPanel::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (34).reduced (10, 6);
    if (hide.isVisible())
    {
        hide.setBounds (top.removeFromRight (24));
        top.removeFromRight (4);
    }
    dock.setBounds (top.removeFromRight (62));
    pages.setBounds (top.removeFromLeft (150));
    grip.setBounds (top);
    ai.setBounds (r.withTrimmedLeft (1));
    auto row = r.removeFromTop (34).reduced (14, 4);
    voice.setBounds (row.removeFromLeft (100));
    row.removeFromLeft (6);
    if (mic.isVisible())
    {
        mic.setBounds (row.removeFromLeft (50));
        row.removeFromLeft (6);
    }
    devices.setBounds (row.removeFromLeft (76));
    auto second = r.removeFromTop (30).reduced (14, 2);
    video.setBounds (second.removeFromLeft (100));
    second.removeFromLeft (6);
    touch.setBounds (second.removeFromLeft (90));
    r.removeFromTop (peopleHeight() + 14);
    videos.place (ai.isVisible() ? Rectangle<int>() : r.removeFromTop (videosHeight()).reduced (14, 0));

    auto bottom = r.removeFromBottom (84).withTrimmedTop (12).reduced (10, 8);
    auto right = bottom.removeFromRight (52);
    send.setBounds (right.removeFromBottom (26));
    right.removeFromBottom (4);
    attach.setBounds (right.removeFromBottom (26));
    bottom.removeFromRight (6);
    input.setBounds (bottom);
    // whoever read the newest message still does when videos come above it
    const bool atEnd = viewport.getViewPositionY() + viewport.getViewHeight() >= messages->getHeight() - 40;
    viewport.setBounds (r.withTrimmedLeft (1));
    refresh();
    if (atEnd)
        viewport.setViewPosition (0, jmax (0, messages->getHeight() - viewport.getViewHeight()));
}

void ChatPanel::refresh()
{
    const bool talking = session.voice().isRunning();
    voice.setButtonText (talking ? "LEAVE VOICE" : "JOIN VOICE");
    voice.setToggleState (talking, dontSendNotification);
    video.setToggleState (videos.isSharing(), dontSendNotification);
    touch.setToggleState (videos.isSeeingTouch(), dontSendNotification);
    showLoudness();
    if (ai.isVisible())
        return;
    if (mic.isVisible() != talking)
    {
        mic.setVisible (talking);
        return resized();
    }
    mic.setToggleState (talking && ! session.voice().getLink()->isMuted(), dontSendNotification);
    if (viewport.getY() != 98 + peopleHeight() + 14 + videosHeight() && getHeight() > 300)
        return resized();       // somebody came or went

    if (viewport.getWidth() > 0)
    {
        const bool atEnd = viewport.getViewPositionY() + viewport.getViewHeight() >= messages->getHeight() - 40;
        if (messages->rebuild (viewport.getWidth() - viewport.getScrollBarThickness()) || atEnd)
            viewport.setViewPosition (0, jmax (0, messages->getHeight() - viewport.getViewHeight()));
    }
    repaint();
}

void ChatPanel::timerCallback()     { if (mic.isVisible()) repaint (mic.getBounds().expanded (0, 6)); }

/** The name goes to the beginning of what is being written, instead of another one. */
void ChatPanel::address (const String& name)
{
    if (addressed.isNotEmpty() && input.getText().startsWith (addressed))
    {
        input.setHighlightedRegion ({ 0, addressed.length() + (input.getText()[addressed.length()] == ' ' ? 1 : 0) });
        input.insertTextAtCaret ({});
    }
    addressed = name;
    input.setCaretPosition (0);
    input.setFont (look::font (11.5f));
    input.setColour (TextEditor::textColourId, look::person (name));
    input.insertTextAtCaret (name);
    input.setFont (look::font (13, false));
    input.setColour (TextEditor::textColourId, look::text);
    input.insertTextAtCaret (" ");
    input.setCaretPosition (input.getTotalNumChars());
    input.grabKeyboardFocus();
}

void ChatPanel::mouseUp (const MouseEvent& e)
{
    const auto row = (e.y - firstPerson) / personHeight - 1;
    const auto& others = session.client().getOthers();
    if (e.mods.isPopupMenu() && ! ai.isVisible() && e.y >= firstPerson && isPositiveAndBelow (row, (int) others.size()))
        address (others[(size_t) row].name);
}

void ChatPanel::filesDropped (const StringArray& files, int, int)
{
    dropping = false;
    repaint();
    showAi (false);
    Array<File> all;
    for (auto& f : files)
        all.add (File (f));
    session.sendInChat (all);
}

void ChatPanel::textDropped (const String& dropped, int, int)
{
    dropping = false;
    repaint();
    showAi (false);
    const auto text = dropped.trim();
    if (text.startsWithIgnoreCase ("data:"))
        return session.showMessage ("THIS PICTURE HAS NO ADDRESS. COPY IT IN THE BROWSER AND PASTE IT HERE");
    const auto write = [safe = SafePointer<ChatPanel> (this), text]
    {
        if (safe == nullptr)
            return;
        safe->input.setCaretPosition (safe->input.getTotalNumChars());
        safe->input.insertTextAtCaret (text);
        safe->input.grabKeyboardFocus();
    };
    if (text.containsAnyOf (" \n\t") || ! (text.startsWithIgnoreCase ("https://") || text.startsWithIgnoreCase ("http://")))
        return write();
    session.sendFromWeb (text, write);
}

void ChatPanel::chooseFiles()
{
    chooser = std::make_unique<FileChooser> ("Send in the chat", File::getSpecialLocation (File::userPicturesDirectory));
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles | FileBrowserComponent::canSelectMultipleItems,
                          [safe = SafePointer<ChatPanel> (this)] (const FileChooser& c) { if (safe != nullptr) safe->session.sendInChat (c.getResults()); });
}
