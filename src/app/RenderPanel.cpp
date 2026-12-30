#include "RenderPanel.h"
#include "../core/Routing.h"
#include "../core/Edits.h"

using namespace juce;
using namespace nd;

namespace
{
const double rates[] { 44100, 48000, 88200, 96000, 192000 };
const int depths[] { 16, 24, 32 }, sizes[] { 128, 192, 256, 320 };
constexpr int width = 720, rowHeight = 28, gap = 10, titleWidth = 84;

String clockText (double s)
{
    const auto t = jmax (0, roundToInt (s));
    return String (t / 60) + ":" + String (t % 60).paddedLeft ('0', 2);
}
String decibels (double v)      { return v <= finish::silence ? String ("silent") : String (v, 1); }
}

//==============================================================================
void RenderPanel::Sources::fill (const Session& s)
{
    rows.clear();
    rows.push_back ({ {}, "The mix", 0, look::text, true });
    for (auto& p : routing::tree (s.doc()))
        rows.push_back ({ p.track->id, p.track->str ("name"), p.depth, look::track ((int) p.track->num ("colour")), false });
    setSize (100, (int) rows.size() * rowHeight);
}

void RenderPanel::Sources::paint (Graphics& g)
{
    for (size_t i = 0; i < rows.size(); ++i)
    {
        auto& r = rows[i];
        auto area = Rectangle<int> (0, (int) i * rowHeight, getWidth(), rowHeight).reduced (8, 0);
        const auto box = area.removeFromLeft (14).withSizeKeepingCentre (14, 14).toFloat();
        g.setColour (r.on ? look::lit : look::outline);
        g.drawRoundedRectangle (box.reduced (0.5f), look::corner, 1.2f);
        if (r.on)
            g.fillRoundedRectangle (box.reduced (3.5f), look::corner);
        area.removeFromLeft (8 + r.depth * 12);
        g.setColour (r.colour);
        g.fillEllipse (area.removeFromLeft (6).withSizeKeepingCentre (6, 6).toFloat());
        area.removeFromLeft (7);
        g.setColour (r.on ? look::text : look::dim);
        g.setFont (look::font (12.0f, r.on));
        g.drawText (r.name, area, Justification::centredLeft);
        if (i == 0)
        {
            g.setColour (look::outline.withAlpha (0.6f));
            g.fillRect (8, rowHeight - 1, getWidth() - 16, 1);
        }
    }
}

void RenderPanel::Sources::mouseDown (const MouseEvent& e)
{
    const auto i = e.y / rowHeight;
    if (! isPositiveAndBelow (i, (int) rows.size()))
        return;
    rows[(size_t) i].on = ! rows[(size_t) i].on;
    repaint();
    if (onChange)
        onChange();
}

//==============================================================================
RenderPanel::RenderPanel (Session& s, std::function<void()> c) : session (s), close (std::move (c))
{
    setWantsKeyboardFocus (true);
    list.setViewedComponent (&sources, false);
    list.setScrollBarsShown (true, false);
    list.setScrollBarThickness (8);
    sources.onChange = [this] { refresh(); };
    all.onClick  = [this] { for (auto& r : sources.rows) r.on = r.id.isNotEmpty(); refresh(); };
    none.onClick = [this] { for (auto& r : sources.rows) r.on = r.id.isEmpty(); refresh(); };

    // as it was the last time
    const auto last = JSON::parse (session.preference ("render"));
    const auto had = [&] (const char* key, int otherwise, int count) { return last.hasProperty (key) ? jlimit (0, count - 1, (int) last[key]) : otherwise; };
    format.set (had ("format", 0, 3));
    int card48 = 1;
    if (auto* d = session.engine().devices().getCurrentAudioDevice())
        for (int i = 0; i < (int) std::size (rates); ++i)
            if (std::abs (rates[i] - d->getCurrentSampleRate()) < 1)
                card48 = i;
    rate.set (had ("rate", card48, (int) std::size (rates)));
    bits.set (had ("bits", 1, 3));
    kbps.set (had ("kbps", 3, 4));
    level.set (had ("level", 0, 3));
    tail.set (had ("tail", 1, 2));
    dither.set (had ("dither", 1, 2));
    channels.set (had ("channels", 0, 2));
    more.setToggleState ((bool) last["more"], dontSendNotification);
    peakTarget = last.hasProperty ("peak") ? jlimit (-24.0, 0.0, (double) last["peak"]) : -1.0;
    loudnessTarget = last.hasProperty ("loudness") ? jlimit (-40.0, -5.0, (double) last["loudness"]) : -14.0;

    fill();
    folder = session.folder().renders();
    name.setText (File::createLegalFileName (session.projectTitle().isNotEmpty() ? session.projectTitle() : String ("Song")), false);
    name.setFont (look::font (13.0f, false));
    name.setSelectAllWhenFocused (true);
    name.setIndents (8, 6);
    target.setEditable (true);
    target.setFont (look::font (12));
    target.setJustificationType (Justification::centred);
    target.setColour (Label::backgroundColourId, look::control);
    target.onTextChange = [this]
    {
        const auto v = target.getText().retainCharacters ("-0123456789.,").replaceCharacter (',', '.').getDoubleValue();
        if (level.get() == 1)   peakTarget = jlimit (-24.0, 0.0, -std::abs (v));
        else                    loudnessTarget = jlimit (-40.0, -5.0, -std::abs (v));
        refresh();
    };

    for (auto* c : { &range, &plugins, &format, &rate, &bits, &kbps, &level, &tail, &dither, &channels })
        c->onChange = [this] (int) { refresh(); };
    from.onChange = to.onChange = [this] { refresh(); };
    more.onClick = [this] { more.setToggleState (! more.getToggleState(), dontSendNotification); refresh(); };
    folderButton.onClick = [this]
    {
        chooser = std::make_unique<FileChooser> ("Where the files go", folder);
        chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& f)
        {
            if (f.getResult() != File())
                folder = f.getResult();
            refresh();
        });
    };
    go.setToggleState (true, dontSendNotification);
    go.onClick = [this] { if (page == Page::done) leave(); else start(); };
    cancel.onClick = [this] { leave(); };
    show.onClick = [this]
    {
        for (auto& o : outcomes)
            if (o.error.isEmpty())
                return o.file.revealToUser();
        folder.revealToUser();
    };

    for (auto* x : std::initializer_list<Component*> { &list, &all, &none, &range, &plugins, &from, &to, &format, &rate, &bits, &kbps, &more, &level, &target, &tail, &dither, &channels, &name, &folderButton, &go, &cancel, &show })
        addChildComponent (x);
    for (auto* b : { &all, &none, &more, &folderButton, &go, &cancel, &show })
        b->setWantsKeyboardFocus (false);
    refresh();
    if (session.lengthInSeconds() <= 0)
        startTimer (200);           // the project may still be on its way
}

/** The tracks and markers to choose from. */
void RenderPanel::fill()
{
    sources.fill (session);
    from.clear (dontSendNotification);
    to.clear (dontSendNotification);
    int id = 1;
    from.addItem ("Start", id);
    to.addItem ("End", id);
    std::vector<const Entity*> markers;
    for (auto& [_, e] : session.doc().all())
        if (e.type == "marker")
            markers.push_back (&e);
    std::sort (markers.begin(), markers.end(), [] (auto* a, auto* b) { return a->num ("start") < b->num ("start"); });
    for (auto* m : markers)
    {
        const auto text = String (id) + "  " + m->str ("name");
        ++id;
        from.addItem (text, id);
        to.addItem (text, id);
    }
    from.setSelectedId (id > 1 ? 2 : 1, dontSendNotification);
    to.setSelectedId (id > 2 ? 3 : 1, dontSendNotification);
    range.set (! session.range.isEmpty() ? 1 : 0);
}

RenderPanel::~RenderPanel()
{
    session.stopRender();
    remember();
}

void RenderPanel::remember()
{
    auto* o = new DynamicObject();
    var v (o);
    o->setProperty ("format", format.get());
    o->setProperty ("rate", rate.get());
    o->setProperty ("bits", bits.get());
    o->setProperty ("kbps", kbps.get());
    o->setProperty ("level", level.get());
    o->setProperty ("tail", tail.get());
    o->setProperty ("dither", dither.get());
    o->setProperty ("channels", channels.get());
    o->setProperty ("more", more.getToggleState());
    o->setProperty ("peak", peakTarget);
    o->setProperty ("loudness", loudnessTarget);
    session.setPreference ("render", JSON::toString (v, true));
}

void RenderPanel::leave()
{
    MessageManager::callAsync ([c = close] { c(); });
}

Range<double> RenderPanel::seconds() const
{
    const auto end = session.lengthInSeconds();
    const auto at = [&] (double beat) { return edits::beatsToSeconds (session.doc(), beat); };
    switch (range.get())
    {
        case 1:
            if (! session.range.isEmpty())
                return { session.range.seconds.start, session.range.seconds.end };
            if (! session.selectedClips.empty())
            {
                const auto s = edits::extentOf (session.doc(), session.selectedClips);
                return { s.start, jmax (s.start, s.end) };
            }
            return {};
        case 2:
            return session.loop().hasRange() ? Range<double> (at (session.loop().from), at (session.loop().to)) : Range<double>();
        case 3:
        {
            std::vector<double> places;
            for (auto& [_, e] : session.doc().all())
                if (e.type == "marker")
                    places.push_back (at (e.num ("start")));
            std::sort (places.begin(), places.end());
            const auto place = [&] (const ComboBox& b, double otherwise)
            {
                const auto i = b.getSelectedId() - 2;
                return isPositiveAndBelow (i, (int) places.size()) ? places[(size_t) i] : otherwise;
            };
            const auto a = place (from, 0), b = place (to, end);
            return b > a ? Range<double> (a, b) : Range<double>();
        }
        default:
            return { 0, end };
    }
}

void RenderPanel::refresh()
{
    if (format.get() == 1 && bits.get() == 2)
        bits.set (1);                   // FLAC has no floating point
    const auto r = seconds();
    const auto count = std::count_if (sources.rows.begin(), sources.rows.end(), [] (auto& x) { return x.on; });
    if (page == Page::setup)
    {
        problem = session.lengthInSeconds() <= 0 ? "There is nothing in the song yet"
                : count == 0 ? "Tick the mix or a track"
                : r.getLength() < 0.01 ? (range.get() == 1 ? "Nothing is selected: drag over the clips first"
                                        : range.get() == 2 ? "There is no loop: drag in the ruler first"
                                        : range.get() == 3 ? "The second marker has to come after the first" : "")
                : format.get() == 2 && rate.get() > 1 ? "An MP3 has 44.1 or 48 kHz" : "";
        go.setEnabled (problem.isEmpty());
        go.setButtonText (count > 1 ? "RENDER " + String (count) + " FILES" : String ("RENDER"));
    }
    target.setText (level.get() == 1 ? String (peakTarget, 1) + " dB" : String (loudnessTarget, 1) + " LUFS", dontSendNotification);
    sources.repaint();
    resized();
    repaint();
}

void RenderPanel::resized()
{
    const bool setup = page == Page::setup, extra = setup && more.getToggleState();
    lines.clear();
    for (auto* x : getChildren())
        x->setVisible (false);
    const auto put = [] (Component& c, Rectangle<int> r) { c.setBounds (r); c.setVisible (true); };

    const int tall = page == Page::setup ? (extra ? 558 : 438) : page == Page::working ? 190 : jlimit (220, 520, 170 + (int) outcomes.size() * 24);
    card = getLocalBounds().withSizeKeepingCentre (jmin (width, getWidth() - 20), jmin (tall, getHeight() - 20));
    auto area = card.reduced (22, 16);
    area.removeFromTop (34);
    auto bottom = area.removeFromBottom (32);
    area.removeFromBottom (12);

    if (page == Page::working)
    {
        put (cancel, bottom.removeFromRight (120));
        info = area;
        return;
    }
    put (go, bottom.removeFromRight (150));
    bottom.removeFromRight (gap);
    if (page == Page::done)
    {
        go.setButtonText ("DONE");
        go.setEnabled (true);
        put (show, bottom.removeFromRight (150));
        info = area;
        return;
    }
    put (cancel, bottom.removeFromRight (100));
    bottom.removeFromRight (gap);
    info = bottom;

    auto left = area.removeFromLeft (220);
    area.removeFromLeft (22);
    listTitle = left.removeFromTop (18);
    auto under = left.removeFromBottom (24);
    left.removeFromBottom (8);
    put (none, under.removeFromLeft (106));
    put (all, under.removeFromRight (106));
    put (list, left);
    sources.setSize (left.getWidth() - (sources.getHeight() > left.getHeight() ? 8 : 0), sources.getHeight());

    const auto line = [&] (const String& title)
    {
        auto r = area.removeFromTop (rowHeight);
        area.removeFromTop (gap);
        lines.push_back ({ title, r.removeFromLeft (titleWidth) });
        return r;
    };
    put (range, line ("PART"));
    if (range.get() == 3)
    {
        auto r = line ("FROM, TO");
        put (from, r.removeFromLeft ((r.getWidth() - gap) / 2));
        r.removeFromLeft (gap);
        put (to, r);
    }
    put (plugins, line ("PLUGINS"));
    put (format, line ("FORMAT"));
    if (format.get() == 2)      put (kbps, line ("KBIT/S"));
    else                        put (bits, line ("DEPTH"));
    put (rate, line ("KHZ"));
    if (extra)
    {
        auto r = line ("LEVEL");
        if (level.get() != 0)
        {
            put (target, r.removeFromRight (84));
            r.removeFromRight (gap);
        }
        put (level, r);
        put (tail, line ("ENDING"));
        r = line ("CHANNELS");
        put (channels, r.removeFromLeft (150));
        if (format.get() != 2 && bits.get() == 0)
        {
            r.removeFromLeft (gap);
            lines.push_back ({ "DITHER", r.removeFromLeft (56) });
            put (dither, r);
        }
    }
    {
        auto r = line ("NAME");
        put (folderButton, r.removeFromRight (84));
        r.removeFromRight (gap);
        put (name, r);
    }
    put (more, area.removeFromTop (22).removeFromRight (84));
    more.setButtonText (extra ? "LESS" : "MORE");
}

void RenderPanel::paint (Graphics& g)
{
    g.fillAll (Colours::black.withAlpha (0.6f));
    look::drawPanel (g, card.toFloat());
    g.setColour (look::lit);
    g.setFont (look::font (15));
    auto title = card.reduced (22, 16).removeFromTop (24);
    g.drawText (page == Page::setup ? "RENDER" : page == Page::working ? "RENDERING" : "RENDERED", title, Justification::centredLeft);

    if (page == Page::setup)
    {
        const auto r = seconds();
        g.setColour (look::dim);
        g.setFont (look::font (11, false));
        g.drawText (clockText (r.getLength()) + (! session.solo.empty() && sources.rows[0].on ? ", solo is on: only that is in the mix" : ""), title, Justification::centredRight);
        g.setFont (look::font (10));
        g.drawText ("WHAT", listTitle, Justification::centredLeft);
        for (auto& l : lines)
            g.drawText (l.title, l.area, Justification::centredLeft);
        g.setColour (look::background);
        g.fillRoundedRectangle (list.getBounds().toFloat(), look::corner);
        g.setFont (look::font (11, false));
        g.setColour (problem.isEmpty() ? look::dim : look::red);
        g.drawFittedText (problem.isEmpty() ? "To " + (folder == session.folder().renders() ? String ("Renders in the project") : folder.getFullPathName()) : problem, info, Justification::centredLeft, 2);
        return;
    }

    g.setFont (look::font (12, false));
    if (page == Page::working)
    {
        auto r = info;
        const auto* job = session.renderJob();
        g.setColour (look::text);
        g.drawText (job != nullptr ? job->getName() : String(), r.removeFromTop (22), Justification::centredLeft);
        r.removeFromTop (6);
        const auto bar = r.removeFromTop (8).toFloat();
        g.setColour (look::control);
        g.fillRoundedRectangle (bar, look::corner);
        g.setColour (look::lit);
        g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * jlimit (0.0f, 1.0f, job != nullptr ? job->getProgress() : 0.0f)), look::corner);
        return;
    }

    auto r = info;
    auto head = r.removeFromTop (20);
    g.setColour (look::dim);
    g.setFont (look::font (10));
    const auto columns = [] (Rectangle<int>& row) { std::array<Rectangle<int>, 2> c; for (auto& x : c) x = row.removeFromRight (90); return c; };
    auto c = columns (head);
    g.drawText ("TRUE PEAK, DB", c[0], Justification::centredRight);
    g.drawText ("LUFS", c[1], Justification::centredRight);
    for (auto& o : outcomes)
    {
        auto row = r.removeFromTop (24);
        if (row.getHeight() < 20)
            break;
        g.setFont (look::font (12, false));
        if (o.error.isNotEmpty())
        {
            g.setColour (look::red);
            g.drawText (o.name + ": " + o.error, row, Justification::centredLeft);
            continue;
        }
        c = columns (row);
        g.setColour (o.clipped ? look::red : look::text);
        g.drawText (decibels (o.measured.truePeak), c[0], Justification::centredRight);
        g.setColour (look::text);
        g.drawText (decibels (o.measured.loudness), c[1], Justification::centredRight);
        g.drawText (o.file.getFileName() + (o.clipped ? "   clips. MORE > LEVEL > PEAK prevents it" : o.heldBack ? "   quieter than asked, or it would clip" : ""), row, Justification::centredLeft);
    }
}

void RenderPanel::start()
{
    RenderJob::Order o;
    const auto r = seconds();
    o.from = r.getStart();
    o.to = r.getEnd();
    o.tail = tail.get() == 1;
    o.plugins = plugins.get() == 0;
    o.sampleRate = rates[rate.get()];
    auto& f = o.finish;
    f.format = (finish::Format) format.get();
    f.bits = f.format == finish::Format::flac ? jmin (24, depths[bits.get()]) : depths[bits.get()];
    f.kbps = sizes[kbps.get()];
    f.dither = dither.get() == 1;
    f.mono = channels.get() == 1;
    f.level = (finish::Level) level.get();
    f.target = level.get() == 1 ? peakTarget : loudnessTarget;

    folder.createDirectory();
    auto title = File::createLegalFileName (name.getText().trim());
    if (title.isEmpty())
        title = "Song";
    std::set<String> taken;             // two tracks can have the same name, and nothing is overwritten
    for (auto& s : sources.rows)
        if (s.on)
        {
            const auto wanted = s.id.isEmpty() ? title : title + " - " + File::createLegalFileName (s.name);
            auto file = folder.getChildFile (wanted + f.extension());
            for (int n = 2; file.exists() || taken.count (file.getFullPathName().toLowerCase()) != 0; ++n)
                file = folder.getChildFile (wanted + " " + String (n) + f.extension());
            taken.insert (file.getFullPathName().toLowerCase());
            o.items.push_back ({ s.id, s.name, file });
        }

    problem = session.startRender (std::move (o), [safe = SafePointer<RenderPanel> (this)] (auto& results)
    {
        if (safe == nullptr)
            return;
        safe->stopTimer();
        safe->outcomes = results;
        safe->page = Page::done;
        safe->refresh();
    });
    if (problem.isNotEmpty())
        return repaint();
    page = Page::working;
    grabKeyboardFocus();
    startTimer (60);
    refresh();
}

void RenderPanel::timerCallback()
{
    if (page == Page::working)
        return repaint (card);
    if (session.lengthInSeconds() <= 0)
        return;
    stopTimer();
    fill();
    refresh();
}

bool RenderPanel::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey)
        leave();
    else if (k == KeyPress::returnKey && page != Page::working && go.isEnabled())
        go.onClick();
    return true;                        // the keys of the window below do nothing now
}

/** A click beside it does nothing: it would be a pity to lose what is ticked. */
void RenderPanel::mouseDown (const MouseEvent&)     { grabKeyboardFocus(); }
