#include "ClickPanel.h"
#include "Mixer.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int units[] { 2, 4, 8, 16 }, divisions[] { 1, 2, 3, 4, 6 };

int indexOf (const int* all, int count, int value, int otherwise)
{
    for (int i = 0; i < count; ++i)
        if (all[i] == value)
            return i;
    return otherwise;
}

std::pair<int, int> metreOf (const Session& s)
{
    const auto& c = const_cast<Session&> (s).engine().clickSettings();
    if (c.beats > 0)
        return { c.beats, c.unit };
    return { roundToInt (s.doc().project().num ("sigNum")), roundToInt (s.doc().project().num ("sigDen")) };
}
}

//==============================================================================
ClickPanel::Pattern::Pattern (Session& s) : session (s)
{
    setTooltip ("Click a beat: accent, normal, silent");
    startTimerHz (30);
}

int ClickPanel::Pattern::count() const              { return jmax (1, metreOf (session).first); }
double ClickPanel::Pattern::beatLength() const      { return 4.0 / jmax (1, metreOf (session).second); }

void ClickPanel::Pattern::paint (Graphics& g)
{
    const auto n = count();
    const auto w = jmin (46.0f, (float) getWidth() / (float) n);
    const auto& s = session.engine().clickSettings();
    for (int i = 0; i < n; ++i)
    {
        const auto kind = s.kindOf (i);
        const auto full = Rectangle<float> ((float) i * w, 0, w - 4, (float) getHeight());
        g.setColour (look::panelDark);
        g.fillRoundedRectangle (full, look::corner);
        const auto colour = kind == 2 ? look::lit : look::text;
        const auto h = kind == 2 ? 1.0f : kind == 1 ? 0.6f : 0.0f;
        g.setColour (colour.withAlpha (i == lit ? 1.0f : 0.55f));
        g.fillRoundedRectangle (full.withTop (full.getBottom() - full.getHeight() * h), look::corner);
        g.setColour (kind == 0 ? look::faint : look::background);
        g.setFont (look::font (w > 20 ? 11.0f : 9.0f));
        g.drawText (String (i + 1), full.withTop (full.getBottom() - 18), Justification::centred);
    }
}

void ClickPanel::Pattern::mouseDown (const MouseEvent& e)
{
    const auto n = count();
    const auto i = (int) ((float) e.x / jmin (46.0f, (float) getWidth() / (float) n));
    if (! isPositiveAndBelow (i, n))
        return;
    auto s = session.engine().clickSettings();
    String all;
    for (int k = 0; k < n; ++k)
        all << (k == i ? (s.kindOf (k) + 2) % 3 : s.kindOf (k));
    s.pattern = all;
    session.setClickSettings (s);
}

void ClickPanel::Pattern::timerCallback()
{
    const auto now = session.isPlaying() ? (int) (std::fmod (std::floor (session.getBeat() / beatLength() + 1.0e-6), count())) : -1;
    if (std::exchange (lit, now) != now)
        repaint();
}

//==============================================================================
ClickPanel::ClickPanel (Session& s)
    : session (s),
      volume ("VOLUME", look::text, volumeText), accent ("ACCENT", look::lit, volumeText),
      beat ("BEAT", look::text, volumeText), between ("BETWEEN", look::lit, volumeText), pattern (s)
{
    on.onClick = [this] { session.toggleClick(); };
    add.onClick = [this] { chooseSound (false); };
    accentSound.onClick = [this] { showAccentMenu(); };
    accentName.setText ("FIRST BEAT", dontSendNotification);
    accentName.setFont (look::font (10));
    accentName.setColour (Label::textColourId, look::dim);

    const auto bind = [this] (look::LabelledKnob& k, double ClickSettings::* value)
    {
        k.slider.setRange (-60, 12);
        k.slider.setSkewFactorFromMidPoint (-14);
        k.slider.setDoubleClickReturnValue (true, ClickSettings().*value);
        k.slider.onValueChange = [this, &k, value] { change ([&] (auto& c) { c.*value = k.slider.getValue(); }); k.repaint(); };
        addAndMakeVisible (k);
    };
    bind (volume, &ClickSettings::volume);
    bind (accent, &ClickSettings::accent);
    bind (beat, &ClickSettings::beat);
    bind (between, &ClickSettings::between);

    whose.onChange = [this] (int i)
    {
        const auto [beats, u] = metreOf (session);
        change ([&, b = beats, un = u] (auto& c) { c.beats = i == 0 ? 0 : b; c.unit = un; });
    };
    fewer.onClick = [this] { const auto [b, u] = metreOf (session); setMetre (b - 1, u); };
    more.onClick = [this] { const auto [b, u] = metreOf (session); setMetre (b + 1, u); };
    unit.onChange = [this] (int i) { setMetre (metreOf (session).first, units[i]); };
    division.onChange = [this] (int i) { change ([i] (auto& c) { c.division = divisions[i]; }); };

    countIn.onChange = [this] (int i) { session.setCountIn (i); };

    for (auto* c : std::initializer_list<Component*> { &countIn, &on, &add, &accentName, &accentSound, &whose, &fewer, &more, &unit, &division, &pattern })
        addAndMakeVisible (c);
    rebuildSounds();
    session.addChangeListener (this);
    refresh();
}

ClickPanel::~ClickPanel()       { session.removeChangeListener (this); }

void ClickPanel::change (std::function<void (ClickSettings&)> f)
{
    auto s = session.engine().clickSettings();
    f (s);
    session.setClickSettings (s);
}

void ClickPanel::setMetre (int beats, int u)
{
    beats = jlimit (1, 32, beats);
    if (session.engine().clickSettings().beats > 0)
        change ([=] (auto& c) { c.beats = beats; c.unit = u; });
    else
        session.perform ({ Change::set (Document::projectId, { { "sigNum", beats }, { "sigDen", u } }) }, "metre");
}

StringArray ClickPanel::ownSounds() const       { return StringArray::fromLines (session.preference ("clickSounds")); }

void ClickPanel::rebuildSounds()
{
    sounds.clear();
    auto all = ClickSounds::names();
    for (auto& f : ownSounds())
        if (f.isNotEmpty())
            all.add (f);
    for (auto& name : all)
    {
        const bool own = File::isAbsolutePath (name);
        auto* b = sounds.add (new look::Button (own ? File (name).getFileNameWithoutExtension() : name.toUpperCase(), look::lit, own ? name + ". Right-click to take it off the list" : String()));
        b->setName (name);
        b->onClick = [this, name, own, b]
        {
            if (own && b->rightClick)
            {
                auto left = ownSounds();
                left.removeString (name);
                session.setPreference ("clickSounds", left.joinIntoString ("\n"));
                MessageManager::callAsync ([safe = SafePointer<ClickPanel> (this)] { if (safe != nullptr) safe->rebuildSounds(); });
                return;
            }
            change ([&] (auto& c) { c.sound = name; });
        };
        addAndMakeVisible (b);
    }
    resized();
    refresh();
}

void ClickPanel::chooseSound (bool forAccent)
{
    chooser = std::make_unique<FileChooser> ("Choose a click sound", File::getSpecialLocation (File::userMusicDirectory), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this, forAccent] (const FileChooser& c)
    {
        const auto f = c.getResult();
        if (f == File())
            return;
        if (ClickSounds::make (f.getFullPathName(), false, 48000).getNumSamples() == 0)
            return session.showMessage ("THIS FILE CANNOT BE READ");
        auto all = ownSounds();
        all.removeEmptyStrings();
        all.addIfNotAlreadyThere (f.getFullPathName());
        session.setPreference ("clickSounds", all.joinIntoString ("\n"));
        change ([&] (auto& s) { (forAccent ? s.accentSound : s.sound) = f.getFullPathName(); });
        rebuildSounds();
    });
}

void ClickPanel::showAccentMenu()
{
    const auto now = session.engine().clickSettings().accentSound;
    const auto set = [this] (const String& n) { return [this, n] { change ([&] (auto& c) { c.accentSound = n; }); }; };
    PopupMenu m;
    m.addItem ("Same sound, higher", true, now.isEmpty(), set ({}));
    m.addSeparator();
    for (auto* b : sounds)
        m.addItem (b->getButtonText(), true, now == b->getName(), set (b->getName()));
    m.addSeparator();
    m.addItem ("Own sound...", [this] { chooseSound (true); });
    m.showMenuAsync (PopupMenu::Options().withTargetComponent (accentSound));
}

void ClickPanel::refresh()
{
    const auto& s = session.engine().clickSettings();
    on.setToggleState (session.engine().isClickOn(), dontSendNotification);
    for (auto* b : sounds)
        b->setToggleState (b->getName() == s.sound, dontSendNotification);
    accentSound.setButtonText (s.accentSound.isEmpty() ? "SAME, HIGHER" : File::isAbsolutePath (s.accentSound) ? File (s.accentSound).getFileNameWithoutExtension() : s.accentSound.toUpperCase());
    for (auto& [k, v] : std::initializer_list<std::pair<look::LabelledKnob*, double>> { { &volume, s.volume }, { &accent, s.accent }, { &beat, s.beat }, { &between, s.between } })
    {
        k->slider.setValue (v, dontSendNotification);
        k->repaint();
    }
    whose.set (s.beats > 0 ? 1 : 0);
    unit.set (indexOf (units, 4, metreOf (session).second, 1));
    countIn.set (session.countIn());
    division.set (indexOf (divisions, 5, s.division, 0));
    pattern.repaint();
    repaint();
}

void ClickPanel::paint (Graphics& g)
{
    g.fillAll (look::raised);
    g.setColour (look::outline);
    g.drawRect (getLocalBounds());
    g.setFont (look::font (10));
    g.setColour (look::dim);
    g.drawText ("SOUND", soundTitle, Justification::left);
    g.drawText ("METRE", metreTitle, Justification::left);
    g.drawText ("BETWEEN THE BEATS", divisionTitle, Justification::left);
    g.drawText ("COUNT-IN BEFORE RECORDING", countTitle, Justification::left);
    g.setColour (look::text);
    g.setFont (look::font (14));
    g.drawText (String (metreOf (session).first), beatsText, Justification::centred);
}

int ClickPanel::heightFor (int width)       { return layOut (width); }
void ClickPanel::resized()                  { layOut (getWidth()); }

int ClickPanel::layOut (int width)
{
    constexpr int gap = 5, line = 21;
    auto all = Rectangle<int> (0, 0, width, 10000).reduced (8, 8);
    const bool wide = all.getWidth() >= 330;
    auto left = wide ? all.removeFromLeft (all.getWidth() / 2 - 5) : all;
    if (wide)
        all.removeFromLeft (10);

    // what it sounds like
    auto row = left.removeFromTop (line);
    on.setBounds (row.removeFromLeft (row.getWidth() / 2 - 2));
    add.setBounds (row.withTrimmedLeft (4));
    left.removeFromTop (gap);
    soundTitle = left.removeFromTop (13);
    const auto perRow = jmax (2, left.getWidth() / 62);
    for (int i = 0; i < sounds.size(); i += perRow)
    {
        row = left.removeFromTop (18);
        left.removeFromTop (2);
        const auto w = row.getWidth() / perRow;
        for (int k = i; k < jmin (i + perRow, sounds.size()); ++k)
            sounds[k]->setBounds (row.removeFromLeft (w).withTrimmedRight (3));
    }
    left.removeFromTop (3);
    row = left.removeFromTop (19);
    accentName.setBounds (row.removeFromLeft (72).withTrimmedLeft (-4));
    accentSound.setBounds (row);
    left.removeFromTop (gap);
    countTitle = left.removeFromTop (13);
    countIn.setBounds (left.removeFromTop (line));
    left.removeFromTop (gap);

    // how loud, and when
    auto right = wide ? all : left;
    row = right.removeFromTop (72);
    const auto w = row.getWidth() / 4;
    for (auto* k : { &volume, &accent, &beat, &between })
        k->setBounds (row.removeFromLeft (w));
    right.removeFromTop (gap);

    metreTitle = right.removeFromTop (13);
    row = right.removeFromTop (line);
    more.setBounds (row.removeFromRight (24));
    beatsText = row.removeFromRight (26);
    fewer.setBounds (row.removeFromRight (24));
    row.removeFromRight (6);
    whose.setBounds (row);
    right.removeFromTop (4);
    unit.setBounds (right.removeFromTop (line));
    right.removeFromTop (gap);
    divisionTitle = right.removeFromTop (13);
    division.setBounds (right.removeFromTop (line));
    right.removeFromTop (gap);

    const auto bottom = wide ? jmax (left.getY(), right.getY()) : right.getY();
    if (wide)
        pattern.setBounds (8, bottom, width - 16, 30);
    else
        pattern.setBounds (right.getX(), bottom, right.getWidth(), 30);
    return pattern.getBottom() + 8;
}
