#include "MediaPanel.h"
#include "Timeline.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int margin = 12;

String withoutPath (const String& place)        { return place.fromLastOccurrenceOf ("/", false, false); }

void ask (const String& title, const String& text, const String& yes, std::function<void()> then)
{
    AlertWindow::showOkCancelBox (MessageBoxIconType::NoIcon, title, text, yes, "Cancel", nullptr,
                                  ModalCallbackFunction::create ([then = std::move (then)] (int r) { if (r == 1) then(); }));
}
}

/** Plays one file, or a part of it, where the master plays. */
class MediaPanel::Player : public AudioIODeviceCallback
{
public:
    explicit Player (Session& s) : session (s)          { reading.startThread(); }
    ~Player() override                                  { stop(); }

    void play (const String& id, const File& file, double from, double seconds)
    {
        stop();
        AudioFormatManager formats;
        formats.registerBasicFormats();
        std::unique_ptr<AudioFormatReader> r (formats.createReaderFor (file));
        if (r == nullptr || r->sampleRate <= 0)
            return;
        const auto rate = r->sampleRate;
        mono = r->numChannels == 1;
        const auto first = (int64) (from * rate), many = jmin (r->lengthInSamples - first, (int64) (seconds * rate));
        if (many <= 0)
            return;
        source = std::make_unique<AudioFormatReaderSource> (new AudioSubsectionReader (r.release(), first, many, true), true);
        transport.setSource (source.get(), 65536, &reading, rate, 2);

        pair = 0;
        const auto outputs = session.engine().getOutputs();
        for (size_t i = 0; i < outputs.size(); ++i)
            if (outputs[i].id == session.engine().getMasterOutput().id)
                pair = (int) i;
        playing = id;
        transport.start();
        session.engine().devices().addAudioCallback (this);
    }

    void stop()
    {
        session.engine().devices().removeAudioCallback (this);
        transport.stop();
        transport.setSource (nullptr);
        source.reset();
        playing = {};
    }

    bool isOver() const         { return playing.isNotEmpty() && ! transport.isPlaying(); }
    String playing;

    void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int channels, int samples, const AudioIODeviceCallbackContext&) override
    {
        for (int c = 0; c < channels; ++c)
            if (out[c] != nullptr)
                FloatVectorOperations::clear (out[c], samples);
        if (channels == 0 || samples > stereo.getNumSamples())
            return;
        AudioSourceChannelInfo info (&stereo, 0, samples);
        transport.getNextAudioBlock (info);
        const int first = pair * 2 < channels ? pair * 2 : 0;
        for (int c = 0; c < jmin (2, channels - first); ++c)
            if (out[first + c] != nullptr)
                FloatVectorOperations::copy (out[first + c], stereo.getReadPointer (mono ? 0 : c), samples);
    }
    void audioDeviceAboutToStart (AudioIODevice* d) override
    {
        stereo.setSize (2, jmax (8192, d->getCurrentBufferSizeSamples()));
        transport.prepareToPlay (d->getCurrentBufferSizeSamples(), d->getCurrentSampleRate());
    }
    void audioDeviceStopped() override                  { transport.releaseResources(); }

private:
    Session& session;
    TimeSliceThread reading { "TORCH listen" };
    std::unique_ptr<AudioFormatReaderSource> source;
    AudioTransportSource transport;
    AudioBuffer<float> stereo { 2, 8192 };
    int pair = 0;
    bool mono = false;
};

//==============================================================================
MediaPanel::MediaPanel (Session& s, std::function<void (const String&)> show)
    : session (s), showClip (std::move (show)), player (std::make_unique<Player> (s))
{
    auto& h = table.getHeader();
    const auto flags = TableHeaderComponent::defaultFlags & ~TableHeaderComponent::appearsOnColumnMenu;
    h.addColumn ("NAME", nameColumn, 190, 80, 600, flags);
    h.addColumn ("TRACK", trackColumn, 150, 60, 400, flags);
    h.addColumn ("START", startColumn, 76, 60, 140, flags);
    h.addColumn ("LENGTH", lengthColumn, 76, 60, 140, flags);
    h.addColumn ("FILE", fileColumn, 210, 80, 800, flags);
    h.addColumn ("FORMAT", formatColumn, 170, 80, 300, flags);
    h.addColumn ("SIZE", sizeColumn, 70, 50, 120, flags);
    h.addColumn ("DETAILS", detailsColumn, 170, 60, 600, flags);
    h.setSortColumnId (sortedBy, forwards);
    h.setStretchToFitActive (true);
    h.setPopupMenuActive (false);
    h.setColour (TableHeaderComponent::backgroundColourId, look::raised);
    h.setColour (TableHeaderComponent::outlineColourId, look::outline);
    h.setColour (TableHeaderComponent::textColourId, look::dim);
    h.setColour (TableHeaderComponent::highlightColourId, look::control);
    table.setHeaderHeight (24);
    table.setRowHeight (24);
    table.setColour (ListBox::backgroundColourId, look::panelDark);
    table.setMultipleSelectionEnabled (true);
    table.getViewport()->setScrollBarThickness (10);
    table.getViewport()->setScrollOnDragMode (Viewport::ScrollOnDragMode::never);       // files are dragged out of the list

    search.setFont (look::font (12, false));
    search.setJustification (Justification::centredLeft);
    search.setTextToShowWhenEmpty ("Search", look::faint);
    search.onTextChange = [this] { filter(); };
    pages.onChange = [this] (int) { pageChanged(); };
    listen.onClick = [this] { toggleListen(); };
    find.onClick = [this] { findIn(); };
    copy.onClick = [this] { session.copyMedia(); };
    move.onClick = [this] { askToMove(); };
    clear.onClick = [this]
    {
        // the chosen ones, or all of them
        std::vector<String> names;
        for (int i = 0; i < table.getNumSelectedRows(); ++i)
            if (const auto r = table.getSelectedRow (i); isPositiveAndBelow (r, (int) rows.size()) && rows[(size_t) r].clip.isEmpty())
                names.push_back (rows[(size_t) r].file);
        askToDelete (names.empty() ? session.unusedAudio() : names);
    };
    for (auto* c : std::initializer_list<Component*> { &pages, &search, &table, &listen, &find, &clear, &copy, &move })
        addAndMakeVisible (c);
    addChildComponent (under);
    for (auto* b : std::initializer_list<Button*> { &listen, &find, &clear, &copy, &move })
        b->setWantsKeyboardFocus (false);
    session.addChangeListener (this);
    setWantsKeyboardFocus (true);
    setSize (1080, 560);
    refresh();
    startTimerHz (5);
}

MediaPanel::~MediaPanel()
{
    session.removeChangeListener (this);
    reader.removeAllJobs (true, 10000);
}

void MediaPanel::paint (Graphics& g)
{
    g.fillAll (look::background);
    // what the program has to say appears in the main window, which may lie behind this one
    const auto notice = session.getMessage();
    g.setFont (look::font (10));
    g.setColour (notice.isNotEmpty() ? look::orange : look::dim);
    g.drawFittedText (notice.isNotEmpty() ? notice : under.isVisible() ? String() : totals, margin, getHeight() - 74, getWidth() - 2 * margin, 26, Justification::centredLeft, 1);
}

void MediaPanel::resized()
{
    auto r = getLocalBounds().reduced (margin, 10);
    auto top = r.removeFromTop (28);
    pages.setBounds (top.removeFromLeft (500));
    search.setBounds (top.removeFromRight (jmin (260, top.getWidth() - 10)));
    under.setBounds (r.withTrimmedTop (2).withTrimmedBottom (28));
    r.removeFromTop (8);
    auto bottom = r.removeFromBottom (28);
    r.removeFromBottom (34);
    table.setBounds (r);
    listen.setBounds (bottom.removeFromLeft (80));
    bottom.removeFromLeft (6);
    find.setBounds (bottom.removeFromLeft (126));
    bottom.removeFromLeft (6);
    clear.setBounds (bottom.removeFromLeft (136));
    move.setBounds (bottom.removeFromRight (236));
    bottom.removeFromRight (6);
    copy.setBounds (bottom.removeFromRight (236));
}

void MediaPanel::pageChanged()
{
    const bool files = pages.get() == transfers;
    for (auto* c : std::initializer_list<Component*> { &search, &table, &listen, &find, &clear, &copy, &move })
        c->setVisible (! files);
    under.setVisible (files);
    filter();
    repaint();
}

bool MediaPanel::keyPressed (const KeyPress& k)
{
    if (under.isVisible())
        return false;
    if (k == KeyPress::spaceKey)
        toggleListen();
    else if (k == KeyPress::returnKey && chosen() != nullptr && chosen()->clip.isNotEmpty())
        showClip (chosen()->clip);
    else
        return false;
    return true;
}

//==============================================================================
void MediaPanel::changeListenerCallback (ChangeBroadcaster*)        { refresh(); }

void MediaPanel::timerCallback()
{
    if (player->isOver())
    {
        player->stop();
        filter();
    }
    // somebody may tidy up in the folder meanwhile
    if (++ticks % 15 == 0 && isShowing())
        if (const auto now = (int) session.missingAudio().size(); now != missing)
            refresh();
    repaint (0, getHeight() - 74, getWidth(), 26);
}

void MediaPanel::refresh()
{
    const auto& d = session.doc();
    all.clear();
    const bool seconds = session.view.seconds;
    const auto bar = edits::barLength (d);
    const auto placeText = [&] (double beat)
    {
        if (seconds)
            return timeText (d.tempo().secondsAt (beat), 2);
        const auto whole = std::floor (beat / bar + 1.0e-6);
        return String ((int) whole + 1) + "." + String ((int) std::floor (beat - whole * bar + 1.0e-6) + 1);
    };

    std::set<String> files;
    int64 bytes = 0;
    int numMidi = 0, numAudio = 0, numMissing = 0;
    for (auto& [id, e] : d.all())
    {
        if (e.type != "audio" && e.type != "midi")
            continue;
        Row r;
        r.clip = id;
        r.midi = e.type == "midi";
        r.name = e.str ("name");
        r.startAt = e.num ("start");
        r.start = placeText (r.startAt);
        const auto span = edits::spanOf (d, e);
        r.seconds = span.end - span.start;
        r.length = timeText (r.seconds, 2);

        const auto* holder = d.find (e.parent());
        const auto* track = holder != nullptr && holder->type == "playlist" ? d.find (holder->parent()) : holder;
        if (track != nullptr)
        {
            r.track = track->str ("name");
            r.colour = (int) track->num ("colour");
            if (const auto* active = track != holder ? d.activePlaylist (track->id) : nullptr; active != nullptr && active->id != holder->id)
                r.track << "  (" << holder->str ("name") << ")";
        }
        StringArray more;
        if (r.midi)
        {
            ++numMidi;
            int low = 127, high = 0;
            const auto notes = d.childrenOfType (id, "note");
            for (auto* n : notes)
            {
                low = jmin (low, (int) n->num ("pitch"));
                high = jmax (high, (int) n->num ("pitch"));
            }
            r.format = "MIDI";
            more.add (String ((int) notes.size()) + (notes.size() == 1 ? " note" : " notes"));
            if (! notes.empty())
                more.add (MidiMessage::getMidiNoteName (low, true, true, 4) + (high > low ? " to " + MidiMessage::getMidiNoteName (high, true, true, 4) : String()));
        }
        else
        {
            ++numAudio;
            r.file = e.str ("file");
            const auto source = session.folder().fileFor (r.file);
            r.missing = ! source.existsAsFile();
            r.place = r.missing ? String ("not here") : withoutPath (session.folder().placeOf (r.file));
            r.size = r.missing ? 0 : source.getSize();
            if (files.insert (r.file).second)
            {
                bytes += r.size;
                numMissing += r.missing ? 1 : 0;
            }
            if (const auto gain = e.num ("gain"); std::abs (gain) > 0.04)
                more.add ((gain > 0 ? "+" : "") + String (gain, 1) + " dB");
            if (e.flag ("warp"))
                more.add ("warped" + (e.num ("tempo") > 0 ? " from " + String (e.num ("tempo"), 1) + " BPM" : String()));
            if (const auto pitch = e.num ("pitch"); std::abs (pitch) > 0.004)
                more.add ((pitch > 0 ? "+" : "") + String (pitch, std::abs (pitch - std::round (pitch)) < 0.004 ? 0 : 2) + " st");
            if (e.str ("eq").isNotEmpty())
                more.add ("EQ");
        }
        r.details = more.joinIntoString (", ");
        all.push_back (r);
    }

    int64 unusedBytes = 0;
    const auto unused = session.unusedAudio();
    for (auto& f : unused)
    {
        Row r;
        r.file = f;
        r.place = withoutPath (session.folder().placeOf (f));
        r.name = r.place.upToLastOccurrenceOf (".", false, false);
        r.size = session.folder().fileFor (f).getSize();
        r.details = "not used by any clip";
        unusedBytes += r.size;
        all.push_back (r);
    }
    totals = String (numAudio) + " AUDIO AND " + String (numMidi) + " MIDI CLIPS.  " + String ((int) files.size()) + " AUDIO FILES, " + File::descriptionOfSizeInBytes (bytes).toUpperCase()
           + (numMissing > 0 ? ".  " + String (numMissing) + " MISSING" : String())
           + (unused.empty() ? String() : ".  " + String ((int) unused.size()) + " UNUSED, " + File::descriptionOfSizeInBytes (unusedBytes).toUpperCase());
    missing = numMissing;
    find.setEnabled (numMissing > 0);
    clear.setEnabled (! unused.empty());
    filter();
    repaint();
}

/** Has the file read, if nobody has done that yet. */
void MediaPanel::ask (const String& file)
{
    if (formats.count (file) != 0 || ! asked.insert (file).second)
        return;
    reader.addJob ([file, source = session.folder().fileFor (file), weak = WeakReference<MediaPanel> (this)]
    {
        Format f { "cannot be read", 0 };
        AudioFormatManager readable;
        readable.registerBasicFormats();
        if (const std::unique_ptr<AudioFormatReader> r (readable.createReaderFor (source)); r != nullptr && r->sampleRate > 0)
        {
            const auto kHz = r->sampleRate / 1000;
            f.seconds = (double) r->lengthInSamples / r->sampleRate;
            f.text = source.getFileExtension().substring (1).toUpperCase() + "  " + String (kHz, std::abs (kHz - std::round (kHz)) < 0.001 ? 0 : 1) + " kHz  "
                   + String ((int) r->bitsPerSample) + (r->usesFloatingPointData ? " bit float  " : " bit  ")
                   + (r->numChannels == 1 ? String ("mono") : r->numChannels == 2 ? String ("stereo") : String ((int) r->numChannels) + " ch");
        }
        MessageManager::callAsync ([weak, file, f]
        {
            if (auto* p = weak.get())
            {
                p->formats[file] = f;
                if (p->asked.size() == p->formats.size())
                    p->filter();            // all of them at once, so that the list does not jump about
            }
        });
    });
}

void MediaPanel::filter()
{
    std::set<String> selected;
    for (int i = 0; i < table.getNumSelectedRows(); ++i)
        if (const auto r = table.getSelectedRow (i); isPositiveAndBelow (r, (int) rows.size()))
            selected.insert (rows[(size_t) r].clip + rows[(size_t) r].file);

    const auto page = pages.get();
    const auto words = StringArray::fromTokens (search.getText().trim(), true);
    rows.clear();
    for (auto r : all)
    {
        const bool unused = r.clip.isEmpty();
        if ((page == everything && unused) || (page == audioOnly && (r.midi || unused)) || (page == midiOnly && ! r.midi)
            || (page == missingOnly && ! r.missing) || (page == unusedOnly && ! unused))
            continue;
        if (! r.midi && ! r.missing)
        {
            ask (r.file);
            if (const auto f = formats.find (r.file); f != formats.end())
            {
                r.format = f->second.text;
                if (unused)
                {
                    r.seconds = f->second.seconds;
                    r.length = timeText (r.seconds, 2);
                }
            }
        }
        r.playing = player->playing.isNotEmpty() && player->playing == r.clip + r.file;
        const auto text = r.name + " " + r.track + " " + r.place + " " + r.format + " " + r.details;
        if (std::all_of (words.begin(), words.end(), [&] (auto& w) { return text.containsIgnoreCase (w); }))
            rows.push_back (r);
    }

    const auto compare = [this] (const Row& a, const Row& b)
    {
        const auto numbers = [] (double x, double y) { return x < y ? -1 : x > y ? 1 : 0; };
        switch (sortedBy)
        {
            case nameColumn:        return a.name.compareNatural (b.name);
            case startColumn:       return numbers (a.startAt, b.startAt);
            case lengthColumn:      return numbers (a.seconds, b.seconds);
            case fileColumn:        return a.place.compareNatural (b.place);
            case formatColumn:      return a.format.compareNatural (b.format);
            case sizeColumn:        return numbers ((double) a.size, (double) b.size);
            case detailsColumn:     return a.details.compareNatural (b.details);
            default:                return a.track.compareNatural (b.track);
        }
    };
    std::stable_sort (rows.begin(), rows.end(), [&] (const Row& a, const Row& b)
    {
        if (const auto c = compare (a, b); c != 0)
            return forwards ? c < 0 : c > 0;
        return a.startAt < b.startAt;
    });

    SparseSet<int> now;
    for (int i = 0; i < (int) rows.size(); ++i)
        if (selected.count (rows[(size_t) i].clip + rows[(size_t) i].file) != 0)
            now.addRange ({ i, i + 1 });
    table.updateContent();
    table.setSelectedRows (now, dontSendNotification);
    table.repaint();
    selectedRowsChanged (0);
}

const MediaPanel::Row* MediaPanel::chosen() const
{
    const auto r = table.getSelectedRow();
    return isPositiveAndBelow (r, (int) rows.size()) ? &rows[(size_t) r] : nullptr;
}

//==============================================================================
void MediaPanel::sortOrderChanged (int column, bool up)
{
    sortedBy = column;
    forwards = up;
    filter();
}

void MediaPanel::paintRowBackground (Graphics& g, int row, int, int, bool selected)
{
    g.fillAll (selected ? look::control.brighter (0.12f) : row % 2 == 0 ? look::panelDark : look::panel);
}

void MediaPanel::paintCell (Graphics& g, int row, int column, int w, int h, bool)
{
    if (! isPositiveAndBelow (row, (int) rows.size()))
        return;
    const auto& r = rows[(size_t) row];
    int x = 8;
    if (column == trackColumn && r.track.isNotEmpty())
    {
        g.setColour (look::track (r.colour));
        g.fillRoundedRectangle (7.0f, (float) h / 2 - 4, 8, 8, 2.5f);
        x = 21;
    }
    const auto text = column == nameColumn ? r.name : column == trackColumn ? r.track : column == startColumn ? r.start : column == lengthColumn ? r.length
                    : column == fileColumn ? r.place : column == formatColumn ? r.format
                    : column == sizeColumn ? (r.size > 0 ? File::descriptionOfSizeInBytes (r.size) : String()) : r.details;
    g.setColour (r.playing && column == nameColumn ? look::green : r.missing && (column == nameColumn || column == fileColumn) ? look::red
                 : column == nameColumn ? look::text : look::dim);
    g.setFont (look::font (11.5f, column == nameColumn));
    g.drawText (text, x, 0, w - x - 4, h, Justification::centredLeft);
}

String MediaPanel::getCellTooltip (int row, int column)
{
    if (! isPositiveAndBelow (row, (int) rows.size()))
        return {};
    const auto& r = rows[(size_t) row];
    if (column == fileColumn && r.file.isNotEmpty() && ! r.missing)
        return session.folder().fileFor (r.file).getFullPathName();
    return column == nameColumn ? r.name : column == detailsColumn ? r.details : String();
}

void MediaPanel::selectedRowsChanged (int)
{
    const auto* r = chosen();
    listen.setEnabled (player->playing.isNotEmpty() || (r != nullptr && ! r->midi && ! r->missing));
    listen.setButtonText (player->playing.isNotEmpty() ? "STOP" : "LISTEN");
    listen.setToggleState (player->playing.isNotEmpty(), dontSendNotification);
}

void MediaPanel::cellClicked (int row, int, const MouseEvent& e)
{
    if (e.mods.isPopupMenu() && isPositiveAndBelow (row, (int) rows.size()))
        showMenu (rows[(size_t) row]);
}

void MediaPanel::cellDoubleClicked (int row, int, const MouseEvent&)
{
    if (isPositiveAndBelow (row, (int) rows.size()) && rows[(size_t) row].clip.isNotEmpty())
        showClip (String (rows[(size_t) row].clip));
}

void MediaPanel::showMenu (const Row& row)
{
    const auto r = row;
    const WeakReference<MediaPanel> weak (this);
    PopupMenu m;
    const auto add = [&] (const String& text, bool enabled, std::function<void()> f)
    {
        m.addItem (text, enabled, false, [weak, f = std::move (f)] { if (weak != nullptr) f(); });
    };
    add ("Show in the project", r.clip.isNotEmpty(), [this, r] { showClip (r.clip); });
    add ("Show the file in its folder", ! r.midi && ! r.missing, [this, r] { session.folder().fileFor (r.file).revealToUser(); });
    add (r.playing ? "Stop" : "Listen", ! r.midi && ! r.missing, [this] { toggleListen(); });
    add ("Rename the clip...", r.clip.isNotEmpty(), [this, r]
    {
        auto* w = new AlertWindow ("Rename the clip", {}, MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", r.name);
        w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([w, weakPanel = WeakReference<MediaPanel> (this), id = r.clip] (int result)
        {
            const auto text = w->getTextEditorContents ("name").trim();
            if (result == 1 && text.isNotEmpty() && weakPanel != nullptr && weakPanel->session.doc().find (id) != nullptr)
                weakPanel->session.perform ({ Change::set (id, { { "name", text } }) });
        }), true);
    });
    m.addSeparator();
    if (r.missing)
        add ("Choose the file...", true, [this, r]
        {
            chooser = std::make_unique<FileChooser> ("The sound of " + r.name, File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this, r] (const FileChooser& c)
            {
                if (c.getResult().existsAsFile())
                    session.replaceMissing (r.file, c.getResult());
            });
        });
    if (r.clip.isEmpty())
        add ("Delete the file...", true, [this, r] { askToDelete ({ r.file }); });
    m.showMenuAsync (PopupMenu::Options());
}

//==============================================================================
void MediaPanel::toggleListen()
{
    if (player->playing.isNotEmpty())
    {
        const auto* r = chosen();
        const bool other = r != nullptr && player->playing != r->clip + r->file;
        player->stop();
        if (! other)
            return filter();
    }
    if (const auto* r = chosen(); r != nullptr && ! r->midi && ! r->missing)
    {
        const auto* c = session.doc().find (r->clip);
        player->play (r->clip + r->file, session.folder().fileFor (r->file), c != nullptr ? c->num ("offset") : 0.0, c != nullptr ? c->num ("length") : 1.0e6);
    }
    filter();
}

void MediaPanel::findIn()
{
    chooser = std::make_unique<FileChooser> ("Where are the missing files? Folders inside are searched too", File());
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories, [this] (const FileChooser& c)
    {
        if (c.getResult().isDirectory())
            session.findMissing (c.getResult());
    });
}

void MediaPanel::askToMove()
{
    if (! session.missingAudio().empty())
        session.copyMedia();
    const auto files = session.movableMedia();
    if (files.empty())
        return session.showMessage ("THERE ARE NO ORIGINALS TO MOVE: EVERYTHING THAT TORCH KNOWS OF IS IN THE PROJECT FOLDER", 8000);
    int64 bytes = 0;
    std::set<String> folders;
    for (auto& [name, f] : files)
    {
        bytes += f.getSize();
        folders.insert (f.getParentDirectory().getFullPathName());
    }
    String places;
    int n = 0;
    for (auto& f : folders)
        if (++n <= 5)
            places << "\n" << f;
    if (n > 5)
        places << "\nand " << (n - 5) << " more folders";
    ::ask ("Move media to the current folder",
           "The project has its own copy of these files already. Moving takes " + String ((int) files.size()) + " originals (" + File::descriptionOfSizeInBytes (bytes)
           + ") away from:\n" + places + "\n\nOther projects that use them, in Reaper for example, will not find them any more. Each file is compared with its copy first, and goes to the recycle bin.",
           "Move", [weak = WeakReference<MediaPanel> (this), files] { if (weak != nullptr) weak->session.moveMedia (files); });
}

void MediaPanel::askToDelete (std::vector<String> names)
{
    if (names.empty())
        return;
    int64 bytes = 0;
    for (auto& n : names)
        bytes += session.folder().fileFor (n).getSize();
    ::ask ("Delete unused files",
           String ((int) names.size()) + (names.size() == 1 ? " file (" : " files (") + File::descriptionOfSizeInBytes (bytes)
           + ") that no clip needs any more go from the project folder to the recycle bin. Undo cannot bring back clips that were made of them.",
           "Delete", [weak = WeakReference<MediaPanel> (this), names] { if (weak != nullptr) weak->session.deleteUnused (names); });
}
