#include "Ara.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <pluginterfaces/vst/ivstcomponent.h>
#include <ARA_API/ARAVST3.h>
#include <map>
#include <set>

namespace nd
{
using juce::String;
using namespace ARA;

namespace
{
constexpr const char* stateMark = "TorchARA1";
constexpr int rolesWanted = kARAPlaybackRendererRole | kARAEditorRendererRole | kARAEditorViewRole;

template <typename Struct, typename Member>
Struct sized (Member Struct::* last)
{
    Struct s {};
    s.structSize = (ARASize) reinterpret_cast<uintptr_t> (&(static_cast<const Struct*> (nullptr)->*last)) + sizeof (Member);
    return s;
}

/** A file being read by the plugin, on whatever thread it likes. */
struct Reader
{
    std::unique_ptr<juce::AudioFormatReader> file;
    bool doubles = false;
};

struct Source
{
    std::string id, name, modificationId;
    juce::File file;
    ARAAudioSourceRef ref = nullptr;
    ARAAudioModificationRef modification = nullptr;
};

struct Region
{
    AraTrack::Clip clip;
    ARAPlaybackRegionRef ref = nullptr;
};

template <typename Ref, typename Object> Ref refOf (Object* o)      { return reinterpret_cast<Ref> (o); }
template <typename Object, typename Ref> Object& from (Ref r)       { return *reinterpret_cast<Object*> (r); }

struct Archive
{
    juce::MemoryBlock data;
    std::string id;                     ///< the version of the plugin's format
};
}

//==============================================================================
struct AraTrack::Impl : Host::AudioAccessControllerInterface, Host::ArchivingControllerInterface, Host::ContentAccessControllerInterface,
                        Host::ModelUpdateControllerInterface, Host::PlaybackControllerInterface
{
    explicit Impl (juce::AudioPluginInstance& p) : plugin (p)       { formats.registerBasicFormats(); }

    bool open()
    {
        struct Finder : juce::ExtensionsVisitor
        {
            void visitVST3Client (const VST3Client& c) override     { component = c.getIComponentPtr(); }
            void visitARAClient (const ARAClient& c) override       { c.createARAFactoryAsync ([this] (juce::ARAFactoryWrapper f) { factory = std::move (f); }); }   // at once for a VST3
            Steinberg::Vst::IComponent* component = nullptr;
            juce::ARAFactoryWrapper factory;
        };
        Finder found;
        plugin.getExtensions (found);
        if (found.component == nullptr || found.factory.get() == nullptr || found.factory.get()->highestSupportedApiGeneration < kARAAPIGeneration_2_0_Final)
            return false;
        factory = std::move (found.factory);

        IPlugInEntryPoint2* entry = nullptr;
        if (found.component->queryInterface (IPlugInEntryPoint2::iid, (void**) &entry) != Steinberg::kResultTrue || entry == nullptr)
            return false;

        auto properties = sized (&ARADocumentProperties::name);
        properties.name = "TORCH";
        const ARAPlugInExtensionInstance* extension = nullptr;
        if (auto* instance = factory.get()->createDocumentControllerWithDocument (&host, &properties))
        {
            controller = std::make_unique<Host::DocumentController> (instance);
            extension = entry->bindToDocumentControllerWithRoles (controller->getRef(), rolesWanted, rolesWanted);
        }
        entry->release();
        if (extension == nullptr)
            return false;
        renderer = std::make_unique<Host::PlaybackRenderer> (extension);
        editorRenderer = std::make_unique<Host::EditorRenderer> (extension);
        view = std::make_unique<Host::EditorView> (extension);

        const Edit edit (*this);
        auto context = sized (&ARAMusicalContextProperties::color);
        context.name = "Song";
        musicalContext = controller->createMusicalContext (refOf<ARAMusicalContextHostRef> (this), &context);
        sequence = controller->createRegionSequence (refOf<ARARegionSequenceHostRef> (this), &sequenceProperties().properties);
        if (editorRenderer->isProvided())
            editorRenderer->addRegionSequence (sequence);
        return true;
    }

    /** The plugin is gone already. */
    ~Impl() override
    {
        if (controller == nullptr)
            return;
        if (musicalContext != nullptr)
        {
            const Edit edit (*this);
            for (auto& [id, r] : regions)
                controller->destroyPlaybackRegion (r->ref);
            regions.clear();
            forgetSources();
            controller->destroyRegionSequence (sequence);
            controller->destroyMusicalContext (musicalContext);
        }
        controller->destroyDocumentController();
    }

    struct Edit
    {
        explicit Edit (Impl& i) : impl (i)      { impl.controller->beginEditing(); }
        ~Edit()                                 { impl.controller->endEditing(); }
        Impl& impl;
    };

    /** Which clips there are may only change while the plugin is not ready to play. It is silent for this moment. */
    struct Pause
    {
        explicit Pause (juce::AudioPluginInstance& p) : plugin (p), rate (p.getSampleRate()), block (p.getBlockSize())
        {
            if (rate > 0 && block > 0)
                plugin.releaseResources();
        }
        ~Pause()
        {
            if (rate > 0 && block > 0)
                plugin.prepareToPlay (rate, block);
        }
        juce::AudioPluginInstance& plugin;
        const double rate;
        const int block;
    };

    //==============================================================================
    struct SequenceProperties { std::string name; ARARegionSequenceProperties properties; };
    const SequenceProperties& sequenceProperties()
    {
        auto& s = sequenceText;
        s.name = song.track.toStdString();
        s.properties = sized (&ARARegionSequenceProperties::color);
        s.properties.name = s.name.c_str();
        s.properties.musicalContextRef = musicalContext;
        return s;
    }

    ARAPlaybackRegionProperties propertiesOf (const Clip& c, const std::string& name) const
    {
        auto p = sized (&ARAPlaybackRegionProperties::color);
        p.transformationFlags = kARAPlaybackTransformationNoChanges;
        p.startInModificationTime = c.offset;
        p.durationInModificationTime = c.length;
        p.startInPlaybackTime = c.start;
        p.durationInPlaybackTime = c.length;
        p.regionSequenceRef = sequence;
        p.name = name.c_str();
        return p;
    }

    /** nullptr if the file can't be read. */
    Source* sourceFor (const Clip& c, std::vector<Source*>& made)
    {
        if (const auto s = sources.find (c.source); s != sources.end())
            return s->second.get();
        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (c.file));
        if (reader == nullptr)
            return nullptr;

        auto s = std::make_unique<Source>();
        s->id = c.source.toStdString();
        s->modificationId = s->id + "-edit";
        s->name = c.name.toStdString();
        s->file = c.file;
        auto p = sized (&ARAAudioSourceProperties::merits64BitSamples);
        p.name = s->name.c_str();
        p.persistentID = s->id.c_str();
        p.sampleCount = reader->lengthInSamples;
        p.sampleRate = reader->sampleRate;
        p.channelCount = (ARAChannelCount) reader->numChannels;
        s->ref = controller->createAudioSource (refOf<ARAAudioSourceHostRef> (s.get()), &p);

        auto m = sized (&ARAAudioModificationProperties::persistentID);
        m.name = s->name.c_str();
        m.persistentID = s->modificationId.c_str();
        s->modification = controller->createAudioModification (s->ref, refOf<ARAAudioModificationHostRef> (s.get()), &m);
        made.push_back (s.get());
        return (sources[c.source] = std::move (s)).get();
    }

    void forgetSources()
    {
        for (auto& [id, s] : sources)
        {
            controller->enableAudioSourceSamplesAccess (s->ref, false);
            controller->destroyAudioModification (s->modification);
            controller->destroyAudioSource (s->ref);
        }
        sources.clear();
    }

    void set (const Song& newSong, std::vector<Clip> clips)
    {
        const bool otherTime = ! (newSong.tempo == song.tempo) || newSong.numerator != song.numerator || newSong.denominator != song.denominator;
        const bool otherName = newSong.track != song.track;
        song = newSong;

        std::map<String, const Clip*> wanted;
        for (auto& c : clips)
            wanted[c.id] = &c;
        bool different = false, others = false;
        for (auto& c : clips)
        {
            const auto r = regions.find (c.id);
            different = different || r == regions.end() || ! (r->second->clip == c);
            others = others || r == regions.end() || r->second->clip.source != c.source;
        }
        for (auto& [id, r] : regions)
            others = others || wanted.count (id) == 0;
        if (! different && ! others && ! otherTime && ! otherName)
            return;

        std::vector<Source*> made;
        const auto pause = others ? std::make_unique<Pause> (plugin) : nullptr;
        {
            const Edit edit (*this);
            if (otherName)
                controller->updateRegionSequenceProperties (sequence, &sequenceProperties().properties);
            if (otherTime)
                controller->updateMusicalContextContent (musicalContext, nullptr, ContentUpdateScopes::everythingIsAffected());

            for (auto i = regions.begin(); i != regions.end();)
            {
                const auto w = wanted.find (i->first);
                if (w == wanted.end() || w->second->source != i->second->clip.source)
                {
                    drop (*i->second);
                    i = regions.erase (i);
                }
                else ++i;
            }
            for (auto& c : clips)
            {
                const auto name = c.name.toStdString();
                const auto p = propertiesOf (c, name);
                if (const auto r = regions.find (c.id); r != regions.end())
                {
                    if (! (r->second->clip == c))
                        controller->updatePlaybackRegionProperties (r->second->ref, &p);
                    r->second->clip = c;
                }
                else if (auto* s = sourceFor (c, made))
                {
                    auto region = std::make_unique<Region>();
                    region->clip = c;
                    region->ref = controller->createPlaybackRegion (s->modification, refOf<ARAPlaybackRegionHostRef> (region.get()), &p);
                    if (renderer->isProvided())
                        renderer->addPlaybackRegion (region->ref);
                    regions[c.id] = std::move (region);
                }
            }
            // what was saved about a file that has only come now
            if (! made.empty())
                restore (made);
        }
        for (auto* s : made)
        {
            const Edit edit (*this);
            controller->enableAudioSourceSamplesAccess (s->ref, true);
        }
        if (others && shown)
            show();
    }

    void drop (Region& r)
    {
        if (renderer->isProvided())
            renderer->removePlaybackRegion (r.ref);
        controller->destroyPlaybackRegion (r.ref);
    }

    //==============================================================================
    void restore (const std::vector<Source*>& only)
    {
        if (saved.data.isEmpty())
            return;
        std::vector<ARAPersistentID> files, edits;
        for (auto* s : only)
        {
            files.push_back (s->id.c_str());
            edits.push_back (s->modificationId.c_str());
        }
        auto filter = sized (&ARARestoreObjectsFilter::audioModificationCurrentIDs);
        filter.documentData = only.size() == sources.size() ? kARATrue : kARAFalse;
        filter.audioSourceIDsCount = files.size();
        filter.audioSourceArchiveIDs = files.data();
        filter.audioModificationIDsCount = edits.size();
        filter.audioModificationArchiveIDs = edits.data();
        controller->restoreObjectsFromArchive (refOf<ARAArchiveReaderHostRef> (&saved), &filter);
    }

    const Archive& store()
    {
        if (changed || saved.id.empty())
        {
            Archive now;
            if (sources.empty() || ! controller->storeObjectsToArchive (refOf<ARAArchiveWriterHostRef> (&now), nullptr))
                return saved;
            now.id = factory.get()->documentArchiveID;
            saved = std::move (now);
            changed = false;
        }
        return saved;
    }

    void load (Archive a)
    {
        saved = std::move (a);
        changed = false;
        if (sources.empty())
            return;

        if (! saved.data.isEmpty())
        {
            const Edit edit (*this);
            std::vector<Source*> all;
            for (auto& [id, s] : sources)
                all.push_back (s.get());
            return restore (all);
        }
        // back to the beginning: the plugin meets the files for the first time again
        std::vector<Clip> clips;
        for (auto& [id, r] : regions)
            clips.push_back (r->clip);
        {
            const Pause pause (plugin);
            const Edit edit (*this);
            for (auto& [id, r] : regions)
                drop (*r);
            regions.clear();
            forgetSources();
        }
        set (song, clips);
    }

    void show()
    {
        shown = true;
        if (! view->isProvided())
            return;
        std::vector<ARAPlaybackRegionRef> all;
        for (auto& [id, r] : regions)
            all.push_back (r->ref);
        auto s = sized (&ARAViewSelection::timeRange);
        s.playbackRegionRefsCount = all.size();
        s.playbackRegionRefs = all.data();
        s.regionSequenceRefsCount = 1;
        s.regionSequenceRefs = &sequence;
        view->notifySelection (&s);
    }

    //==============================================================================
    // the plugin reads audio
    ARAAudioReaderHostRef createAudioReaderForSource (ARAAudioSourceHostRef source, bool use64BitSamples) noexcept override
    {
        auto r = std::make_unique<Reader>();
        r->doubles = use64BitSamples;
        r->file.reset (formats.createReaderFor (from<Source> (source).file));
        return refOf<ARAAudioReaderHostRef> (r.release());
    }
    bool readAudioSamples (ARAAudioReaderHostRef ref, ARASamplePosition position, ARASampleCount count, void* const buffers[]) noexcept override
    {
        auto& r = from<Reader> (ref);
        const auto channels = r.file != nullptr ? (int) r.file->numChannels : 0;
        if (channels == 0)
            return false;
        if (! r.doubles)
            return r.file->read (reinterpret_cast<float* const*> (buffers), channels, position, (int) count);
        juce::AudioBuffer<float> b (channels, (int) count);
        const bool ok = r.file->read (b.getArrayOfWritePointers(), channels, position, (int) count);
        for (int c = 0; c < channels; ++c)
            std::copy_n (b.getReadPointer (c), (size_t) count, static_cast<double*> (buffers[c]));
        return ok;
    }
    void destroyAudioReader (ARAAudioReaderHostRef ref) noexcept override       { delete &from<Reader> (ref); }

    // the plugin saves and loads
    ARASize getArchiveSize (ARAArchiveReaderHostRef ref) noexcept override      { return from<Archive> (ref).data.getSize(); }
    bool readBytesFromArchive (ARAArchiveReaderHostRef ref, ARASize position, ARASize length, ARAByte out[]) noexcept override
    {
        auto& a = from<Archive> (ref).data;
        if (position > a.getSize() || length > a.getSize() - position)
            return false;
        a.copyTo (out, (int) position, length);
        return true;
    }
    bool writeBytesToArchive (ARAArchiveWriterHostRef ref, ARASize position, ARASize length, const ARAByte in[]) noexcept override
    {
        auto& a = from<Archive> (ref).data;
        if (position + length > a.getSize())
            a.setSize (position + length, true);
        a.copyFrom (in, (int) position, length);
        return true;
    }
    void notifyDocumentArchivingProgress (float) noexcept override              {}
    void notifyDocumentUnarchivingProgress (float) noexcept override            {}
    ARAPersistentID getDocumentArchiveID (ARAArchiveReaderHostRef ref) noexcept override    { return from<Archive> (ref).id.c_str(); }

    // tempo and metre
    static bool isKnown (ARAContentType t)      { return t == kARAContentTypeTempoEntries || t == kARAContentTypeBarSignatures; }
    bool isMusicalContextContentAvailable (ARAMusicalContextHostRef, ARAContentType t) noexcept override                { return isKnown (t); }
    ARAContentGrade getMusicalContextContentGrade (ARAMusicalContextHostRef, ARAContentType) noexcept override          { return kARAContentGradeAdjusted; }
    ARAContentReaderHostRef createMusicalContextContentReader (ARAMusicalContextHostRef, ARAContentType t, const ARAContentTimeRange*) noexcept override
    {
        // from one entry to the next the plugin takes the tempo as constant, and before and after them as well
        tempo.clear();
        for (auto& s : song.tempo.steps())
            tempo.push_back ({ s.seconds, s.beat });
        const auto& last = song.tempo.steps().back();
        tempo.push_back ({ last.seconds + 60.0 / last.bpm, last.beat + 1 });
        metre = { song.numerator, song.denominator, 0 };
        return refOf<ARAContentReaderHostRef> (t == kARAContentTypeTempoEntries ? (void*) &tempo : (void*) &metre);
    }
    bool isAudioSourceContentAvailable (ARAAudioSourceHostRef, ARAContentType) noexcept override                        { return false; }
    ARAContentGrade getAudioSourceContentGrade (ARAAudioSourceHostRef, ARAContentType) noexcept override                { return kARAContentGradeInitial; }
    ARAContentReaderHostRef createAudioSourceContentReader (ARAAudioSourceHostRef, ARAContentType, const ARAContentTimeRange*) noexcept override    { return nullptr; }
    ARAInt32 getContentReaderEventCount (ARAContentReaderHostRef r) noexcept override       { return isTempo (r) ? (ARAInt32) tempo.size() : 1; }
    const void* getContentReaderDataForEvent (ARAContentReaderHostRef r, ARAInt32 i) noexcept override
    {
        return isTempo (r) ? (const void*) &tempo[(size_t) i] : (const void*) &metre;
    }
    void destroyContentReader (ARAContentReaderHostRef) noexcept override                   {}
    bool isTempo (ARAContentReaderHostRef r) const                                          { return reinterpret_cast<const void*> (r) == (const void*) &tempo; }

    // something was edited
    void notifyAudioSourceAnalysisProgress (ARAAudioSourceHostRef, ARAAnalysisProgressState, float) noexcept override                                   {}
    void notifyAudioSourceContentChanged (ARAAudioSourceHostRef, const ARAContentTimeRange*, ContentUpdateScopes) noexcept override                     { changed = true; }
    void notifyAudioModificationContentChanged (ARAAudioModificationHostRef, const ARAContentTimeRange*, ContentUpdateScopes) noexcept override         { changed = true; }
    void notifyPlaybackRegionContentChanged (ARAPlaybackRegionHostRef, const ARAContentTimeRange*, ContentUpdateScopes) noexcept override               {}

    // the plugin's own transport buttons
    void requestStartPlayback() noexcept override                                           { if (onPlay) onPlay (true); }
    void requestStopPlayback() noexcept override                                            { if (onPlay) onPlay (false); }
    void requestSetPlaybackPosition (ARATimePosition t) noexcept override                   { if (onPosition) onPosition (t); }
    void requestSetCycleRange (ARATimePosition, ARATimeDuration) noexcept override          {}
    void requestEnableCycle (bool) noexcept override                                        {}

    //==============================================================================
    juce::AudioPluginInstance& plugin;
    juce::AudioFormatManager formats;
    juce::ARAFactoryWrapper factory;
    Host::DocumentControllerHostInstance host { this, this, this, this, this };
    std::unique_ptr<Host::DocumentController> controller;
    std::unique_ptr<Host::PlaybackRenderer> renderer;
    std::unique_ptr<Host::EditorRenderer> editorRenderer;
    std::unique_ptr<Host::EditorView> view;
    ARAMusicalContextRef musicalContext = nullptr;
    ARARegionSequenceRef sequence = nullptr;
    SequenceProperties sequenceText;
    std::vector<ARAContentTempoEntry> tempo;
    ARAContentBarSignature metre {};
    Song song;
    std::map<String, std::unique_ptr<Source>> sources;      ///< stay, even without a clip: undo may bring it back
    std::map<String, std::unique_ptr<Region>> regions;
    Archive saved;
    bool changed = false, shown = false;
    std::function<void (bool)> onPlay;
    std::function<void (double)> onPosition;
};

//==============================================================================
AraTrack::AraTrack (std::unique_ptr<Impl> i) : impl (std::move (i))
{
    impl->onPlay = [this] (bool on)         { if (onPlay) onPlay (on); };
    impl->onPosition = [this] (double t)    { if (onPosition) onPosition (t); };
}

AraTrack::~AraTrack() = default;

std::unique_ptr<AraTrack> AraTrack::open (juce::AudioPluginInstance& p)
{
    auto i = std::make_unique<Impl> (p);
    if (! i->open())
        return nullptr;
    return std::unique_ptr<AraTrack> (new AraTrack (std::move (i)));
}

void AraTrack::set (const Song& s, std::vector<Clip> c)     { impl->set (s, std::move (c)); }
void AraTrack::listen()                                     { impl->controller->notifyModelUpdates(); }
void AraTrack::show()                                       { impl->show(); }

juce::MemoryBlock AraTrack::getState()
{
    listen();
    juce::MemoryBlock plain;
    impl->plugin.getStateInformation (plain);
    auto& a = impl->store();
    if (a.data.isEmpty())
        return plain;
    juce::MemoryBlock out;
    juce::MemoryOutputStream o (out, false);
    o.writeString (stateMark);
    o.writeInt64 ((juce::int64) plain.getSize());
    o << plain;
    o.writeString (a.id);
    o << a.data;
    o.flush();
    return out;
}

static juce::MemoryBlock split (const juce::MemoryBlock& state, Archive& archive)
{
    juce::MemoryInputStream in (state, false);
    if (state.getSize() < 20 || in.readString() != stateMark)
        return state;
    juce::MemoryBlock plain;
    const auto size = in.readInt64();
    if (size < 0 || size > in.getNumBytesRemaining())
        return {};
    in.readIntoMemoryBlock (plain, (juce::pointer_sized_int) size);
    if (size == 0)
        plain.reset();
    archive.id = in.readString().toStdString();
    if (in.getNumBytesRemaining() > 0)
        in.readIntoMemoryBlock (archive.data);
    return plain;
}

void AraTrack::setState (const juce::MemoryBlock& state)
{
    Archive a;
    const auto plain = split (state, a);
    if (! plain.isEmpty())
        impl->plugin.setStateInformation (plain.getData(), (int) plain.getSize());
    impl->load (std::move (a));
}

juce::MemoryBlock AraTrack::pluginPart (const juce::MemoryBlock& state, juce::MemoryBlock* araPart)
{
    Archive a;
    auto plain = split (state, a);
    if (araPart != nullptr)
        *araPart = std::move (a.data);
    return plain;
}
} // namespace nd
