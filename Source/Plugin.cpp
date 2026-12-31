#include "Separator.h"
using namespace juce;

struct Song {
    Buffer mix; std::array<Buffer, NumStems> stems;
    double sr = 44100; bool separated = false; File file; String info;
};
static const int order[] { Vocals, Drums, Bass, Piano, Guitar, Other };
static const char* names[] { "Voces", "Batería", "Bajo", "Piano", "Guitarra", "Otros" };
static const char* files[] { "Vocals", "Drums", "Bass", "Piano", "Guitar", "Other" };
static const uint32 colours[] { 0xffc000ff, 0xff168bff, 0xff00d65b, 0xffffd000, 0xff00d5d5, 0xff999999 };

class Processor : public AudioProcessor {
public:
    Processor() : AudioProcessor(BusesProperties().withOutput("Out", AudioChannelSet::stereo(), true)
                                                  .withInput("In", AudioChannelSet::stereo(), true))
    { formats.registerBasicFormats(); for (auto& g : gain) g = 1.0f; }
    ~Processor() override { cancel = true; pool.removeAllJobs(true, -1); }

    std::shared_ptr<const Song> get() { const SpinLock::ScopedLockType l(lock); return song; }
    void set(std::shared_ptr<const Song> s) {
        playing = false;
        { const SpinLock::ScopedLockType l(lock); song.swap(s); position = 0; }
    }
    void say(const String& t) { const ScopedLock l(textLock); status = t; }
    String said() { const ScopedLock l(textLock); return status; }

    // Todo el trabajo pesado va fuera del hilo de audio y de la interfaz
    void run(std::function<void()> job) {
        if (busy.exchange(true)) return;
        cancel = false; progress = 0;
        pool.addJob([this, job] {
            try { job(); }
            catch (const std::bad_alloc&) { say("Memoria insuficiente"); }
            catch (const std::exception& e) { say(String("Error: ") + e.what()); }
            busy = false;
        });
    }
    void load(File f) {
        run([this, f] {
            std::unique_ptr<AudioFormatReader> r(formats.createReaderFor(f));
            if (! r || r->lengthInSamples <= 0 || r->lengthInSamples > 100000000)
                { say("Archivo no válido o demasiado largo"); return; }
            auto s = std::make_shared<Song>();
            s->sr = r->sampleRate; s->file = f;
            s->mix.setSize(2, (int) r->lengthInSamples);
            r->read(&s->mix, 0, s->mix.getNumSamples(), 0, true, true);
            const int sec = (int) (s->mix.getNumSamples() / s->sr);
            s->info = "Formato: " + f.getFileExtension().substring(1).toUpperCase()
                    + "  |  Duración: " + String::formatted("%02d:%02d", sec / 60, sec % 60)
                    + "  |  " + String(s->sr / 1000.0, 1) + " kHz"
                    + (f.hasFileExtension("mp3;ogg") ? String() : "  |  " + String(r->bitsPerSample) + " bits");
            set(s); say("Canción cargada");
        });
    }
    void process(File model, float overlap, bool enhanced) {
        auto src = get();
        if (! src) { say("Primero carga una canción"); return; }
        run([this, src, model, overlap, enhanced] {
            say("Separando...");
            auto s = std::make_shared<Song>(*src);
            if (separate(s->mix, s->sr, model, overlap, enhanced, s->stems, progress, cancel))
                { s->separated = true; set(s); say("Separación completa"); }
        });
    }
    bool audible(int row) const {
        bool anySolo = false; for (auto& x : solo) anySolo |= x.load();
        const int m = mode;
        if ((m == 1 && row != 0) || (m == 2 && row == 0)) return false;
        return ! mute[row] && (! anySolo || solo[row]);
    }
    void exportStems(File dir, int format) {
        auto s = get();
        if (! s || ! s->separated) { say("Primero procesa la canción"); return; }
        const int m = mode;
        run([this, s, dir, format, m] {
            std::vector<std::pair<String, Buffer>> out;
            if (m == 0 || m == 2) {
                Buffer inst(2, s->mix.getNumSamples()); inst.clear();
                for (int st = 0; st < NumStems; ++st) if (st != Vocals)
                    for (int c = 0; c < 2; ++c)
                        inst.addFrom(c, 0, s->stems[(size_t) st], c, 0, jmin(inst.getNumSamples(), s->stems[(size_t) st].getNumSamples()));
                out.push_back({ "Instrumental", std::move(inst) });
            }
            if (m == 0 || m == 1) out.push_back({ "Vocals", s->stems[Vocals] });
            if (m == 3) for (int r = 0; r < NumStems; ++r) out.push_back({ files[r], s->stems[(size_t) order[r]] });

            float peak = 1.0f;   // ganancia común: evita clipping sin romper el balance
            if (format != 3) for (auto& o : out) peak = jmax(peak, o.second.getMagnitude(0, o.second.getNumSamples()));
            auto folder = dir.getChildFile(s->file.getFileNameWithoutExtension() + "_stems").getNonexistentSibling();
            if (! folder.createDirectory()) { say("No se pudo crear la carpeta"); return; }
            WavAudioFormat wav; FlacAudioFormat flac;
            AudioFormat& f = format == 4 ? (AudioFormat&) flac : (AudioFormat&) wav;
            const int bits = format == 1 ? 16 : format == 3 ? 32 : 24;
            for (auto& o : out) {
                o.second.applyGain(1.0f / peak);
                auto file = folder.getChildFile(o.first + (format == 4 ? ".flac" : ".wav"));
                auto stream = file.createOutputStream();
                if (! stream) { say("No se pudo escribir"); return; }
                std::unique_ptr<AudioFormatWriter> w(f.createWriterFor(stream.get(), s->sr, 2, bits, {}, 5));
                if (! w) { say("Formato no admitido a esta frecuencia"); return; }
                stream.release();
                if (! w->writeFromAudioSampleBuffer(o.second, 0, o.second.getNumSamples())) { say("Error al escribir"); return; }
            }
            say("Exportado en " + folder.getFullPathName());
        });
    }

    void prepareToPlay(double r, int) override { hostRate = r; }
    void releaseResources() override {}
    // Reproduce la vista previa; si está parada, deja pasar el audio del canal
    void processBlock(AudioBuffer<float>& out, MidiBuffer&) override {
        if (! playing) return;
        out.clear();
        const SpinLock::ScopedTryLockType l(lock);
        if (! l.isLocked() || ! song) return;
        const double step = song->sr / hostRate;
        double pos = position;
        float g[NumStems];
        for (int r = 0; r < NumStems; ++r)
            g[r] = audible(r) ? gain[r].load() : 0.0f;
        for (int i = 0; i < out.getNumSamples(); ++i, pos += step) {
            const int k = (int) pos;
            if (k + 1 >= song->mix.getNumSamples()) { playing = false; pos = 0; break; }
            const float t = (float) (pos - k);
            for (int c = 0; c < jmin(2, out.getNumChannels()); ++c) {
                auto read = [&](const Buffer& b) { if (k + 1 >= b.getNumSamples()) return 0.0f;
                    auto* d = b.getReadPointer(c); return d[k] + t * (d[k + 1] - d[k]); };
                float v = 0;
                if (! song->separated) v = read(song->mix);
                else for (int r = 0; r < NumStems; ++r) {
                    const float side = c == 0 ? 1.0f - pan[r] : 1.0f + pan[r];
                    v += g[r] * jmin(1.0f, side) * read(song->stems[(size_t) order[r]]);
                }
                out.setSample(c, i, v);
                if (i == 0) level = std::abs(v);
            }
        }
        position = pos;
    }
    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "VST PRODUCE"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

    std::atomic<float> gain[NumStems], pan[NumStems] {}, progress { 0 }, level { 0 };
    std::atomic<bool> solo[NumStems] {}, mute[NumStems] {}, playing { false }, busy { false }, cancel { false };
    std::atomic<int> mode { 0 };
    std::atomic<double> position { 0 };
private:
    AudioFormatManager formats; SpinLock lock; CriticalSection textLock;
    std::shared_ptr<const Song> song; String status { "Listo" };
    double hostRate = 44100; ThreadPool pool { 1 };
};

struct Style : LookAndFeel_V4 {
    Style() {
        setColour(TextButton::buttonColourId, Colour(0xff151515));
        setColour(TextButton::buttonOnColourId, Colour(0xff9b0000));
        setColour(Slider::thumbColourId, Colour(0xffbbbbbb));
        setColour(Slider::trackColourId, Colour(0xffff1010));
        setColour(Slider::rotarySliderFillColourId, Colour(0xffff1010));
        setColour(ComboBox::backgroundColourId, Colour(0xff0c0c0c));
        setColour(ProgressBar::foregroundColourId, Colour(0xffff1010));
    }
    Font getTextButtonFont(TextButton&, int h) override { return Font(jmin(22.0f, h * 0.55f), Font::bold); }
};

// Lienzo en las mismas coordenadas que la imagen (1672 x 941)
class Canvas : public Component, private Timer {
public:
    explicit Canvas(Processor& x) : p(x) {
        setSize(1672, 941);
        button(load, "Cargar Canción", 1328, 199, 268, 66);
        button(go, "Procesar", 672, 849, 324, 70);
        button(exp, "Exportar Pistas", 1080, 850, 286, 66);
        button(clear, "Limpiar", 1417, 850, 147, 66);
        const char* modes[] { "Voces + Instrumentos", "Voces", "Instrumental", "Separar por Instrumento" };
        for (int i = 0; i < 4; ++i) {
            button(mode[i], modes[i], 33, 462 + i * 45, 345, 45);
            mode[i].setRadioGroupId(1); mode[i].setClickingTogglesState(true);
            mode[i].setToggleState(p.mode == i, dontSendNotification);
            mode[i].onClick = [this, i] { p.mode = i; };
        }
        for (int r = 0; r < NumStems; ++r) {
            const int y = 452 + r * 60 - (r > 3 ? 3 : 0);
            button(solo[r], "Solo", 1330, y, 56, 33);
            button(mute[r], "M", 1406, y, 32, 33);
            solo[r].setClickingTogglesState(true); mute[r].setClickingTogglesState(true);
            solo[r].setToggleState(p.solo[r], dontSendNotification);
            mute[r].setToggleState(p.mute[r], dontSendNotification);
            solo[r].onClick = [this, r] { p.solo[r] = solo[r].getToggleState(); };
            mute[r].onClick = [this, r] { p.mute[r] = mute[r].getToggleState(); };
            slider(panKnob[r], 1454, y - 3, 42, 42, -1, 1, p.pan[r]);
            panKnob[r].setSliderStyle(Slider::RotaryVerticalDrag);
            panKnob[r].onValueChange = [this, r] { p.pan[r] = (float) panKnob[r].getValue(); };
            slider(vol[r], 1502, y + 4, 80, 26, -48, 6, Decibels::gainToDecibels(p.gain[r].load()));
            vol[r].onValueChange = [this, r] { p.gain[r] = Decibels::decibelsToGain((float) vol[r].getValue()); };
        }
        slider(quality, 195, 713, 135, 26, 0, 100, 100);
        addAndMakeVisible(enhanced); enhanced.setBounds(325, 778, 45, 28);
        addAndMakeVisible(format); format.setBounds(66, 878, 360, 34);
        format.addItemList({ "WAV 16-bit", "WAV 24-bit", "WAV 32-bit Float", "FLAC" }, 1);
        format.setSelectedId(2);
        addChildComponent(bar); bar.setBounds(445, 914, 780, 18);
        load.onClick = [this] { choose("Cargar canción", "*.wav;*.mp3;*.flac;*.aiff;*.aif;*.ogg",
                                       false, [this](File f) { p.load(f); }); };
        go.onClick = [this] {
            const float overlap = 0.1f + 0.4f * (float) quality.getValue() / 100.0f;
            const bool e = enhanced.getToggleState();
            auto model = File::getSpecialLocation(File::userDocumentsDirectory)
                             .getChildFile("ELTOROPRODUCE/htdemucs_6s.onnx");
            if (model.existsAsFile()) p.process(model, overlap, e);
            else choose("Selecciona htdemucs_6s.onnx", "*.onnx", false,
                        [this, overlap, e](File f) { p.process(f, overlap, e); });
        };
        exp.onClick = [this] { choose("Carpeta de destino", "*", true,
                                      [this](File d) { p.exportStems(d, format.getSelectedId()); }); };
        clear.onClick = [this] { p.cancel = true; if (! p.busy) p.set(nullptr); };
        startTimerHz(24);
    }
    void mouseDown(const MouseEvent& e) override {   // clic en la onda: play / stop
        if (! Rectangle<int>(410, 288, 1226, 100).contains(e.getPosition())) return;
        if (auto s = p.get()) {
            if (! p.playing) p.position = jlimit(0.0, 1.0, (e.x - 422) / 1205.0) * s->mix.getNumSamples();
            p.playing = ! p.playing;
        }
    }
    void paint(Graphics& g) override {
        g.fillAll(Colour(0xff080808));
        panel(g, { 2, 2, 1668, 48 }); panel(g, { 20, 416, 368, 237 }); panel(g, { 20, 669, 368, 146 });
        panel(g, { 446, 183, 1186, 96 }); panel(g, { 408, 287, 1229, 102 }); panel(g, { 403, 425, 1240, 382 });
        panel(g, { 3, 827, 1666, 112 }); panel(g, { 50, 843, 390, 78 });
        text(g, "VST PRODUCE", 67, 13, 200, 24, 17);
        drawBull(g);
        g.setFont(Font(58.0f, Font::bold | Font::italic)); g.setColour(Colour(0xffcccccc));
        g.drawText("EL TORO", 60, 250, 340, 60, Justification::centred);
        g.setColour(Colour(0xffff1010));
        g.drawText("PRODUCE", 60, 305, 340, 60, Justification::centred);
        g.setFont(Font(88.0f, Font::bold | Font::italic));
        g.drawText("PRODUCE", 705, 58, 500, 90, Justification::left);
        g.setColour(Colour(0xffcccccc)); g.drawText("VST", 490, 58, 210, 90, Justification::left);
        text(g, "S E P A R A D O R   D E   A U D I O   P R O F E S I O N A L", 500, 136, 690, 26, 19);
        g.setFont(Font(34.0f, Font::italic));
        g.drawText("EL TORO PRODUCE", 1330, 85, 310, 45, Justification::centred);
        text(g, "MODO DE SEPARACIÓN", 41, 427, 300, 28, 21);
        text(g, "AJUSTES AVANZADOS", 36, 678, 300, 26, 18);
        text(g, "Calidad  " + String((int) quality.getValue()) + "%", 36, 713, 160, 26, 15);
        text(g, "Modo IA Mejorada (2x tiempo)", 36, 778, 270, 26, 15);
        text(g, "FORMATO DE EXPORTACIÓN", 73, 849, 300, 22, 15);
        auto s = p.get();
        if (s != shown) { shown = s; cache(); }
        text(g, "Canción cargada:", 582, 194, 400, 24, 18);
        text(g, s ? s->file.getFileName() : String("Ninguna"), 582, 220, 720, 30, 23);
        text(g, s ? s->info : String(), 582, 250, 720, 24, 16);
        wave(g, 0, { 422, 292, 1205, 92 }, Colour(0xff6a30ff));
        for (int r = 0; r < NumStems; ++r) {
            const int y = 442 + r * 60;
            g.setColour(Colour(colours[r])); g.fillRect(415, y + 2, 8, 56);
            text(g, names[r], 498, y + 15, 130, 28, 20);
            wave(g, r + 1, { 637, y + 10, 655, 38 }, Colour(colours[r]));
            text(g, String(vol[r].getValue(), 1) + " dB", 1588, y + 17, 70, 24, 14);
        }
        if (s) {
            const double frac = p.position / s->mix.getNumSamples();
            g.setColour(Colours::white); g.fillRect(422 + (int) (1205 * frac), 290, 3, 96);
        }
        text(g, p.said(), 445, 828, 1100, 20, 14);
    }
private:
    static void text(Graphics& g, const String& t, int x, int y, int w, int h, float size) {
        g.setColour(Colours::white); g.setFont(Font(size)); g.drawText(t, x, y, w, h, Justification::centredLeft);
    }
    static void panel(Graphics& g, Rectangle<float> r) {
        g.setGradientFill(ColourGradient(Colour(0xff1c1c1c), r.getX(), r.getY(), Colour(0xff0b0b0b), r.getX(), r.getBottom(), false));
        g.fillRoundedRectangle(r, 14); g.setColour(Colour(0xff383838)); g.drawRoundedRectangle(r, 14, 2);
    }
    static void drawBull(Graphics& g) {   // logo vectorial provisional
        Path horns, head;
        horns.startNewSubPath(130, 75); horns.quadraticTo(95, 150, 185, 160);
        horns.startNewSubPath(350, 75); horns.quadraticTo(385, 150, 295, 160);
        g.setColour(Colour(0xffdddddd)); g.strokePath(horns, PathStrokeType(16));
        head.addQuadrilateral(170, 135, 310, 135, 270, 262, 210, 262);
        g.setColour(Colour(0xffc00808)); g.fillPath(head);
        g.setColour(Colours::white); g.fillEllipse(198, 172, 24, 9); g.fillEllipse(258, 172, 24, 9);
        g.setColour(Colour(0xff555555)); Path band; band.addCentredArc(240, 180, 90, 90, 0, -1.4f, 1.4f, true);
        g.strokePath(band, PathStrokeType(10));
        g.fillRoundedRectangle(135, 165, 34, 70, 14); g.fillRoundedRectangle(311, 165, 34, 70, 14);
    }
    void cache() {
        for (auto& c : peaks) c.clear();
        if (! shown) return;
        for (int k = 0; k <= NumStems; ++k) {
            if (k > 0 && ! shown->separated) break;
            const Buffer& b = k == 0 ? shown->mix : shown->stems[(size_t) order[k - 1]];
            const int step = jmax(1, b.getNumSamples() / 600);
            for (int i = 0; i + step <= b.getNumSamples(); i += step)
                peaks[k].push_back(b.getMagnitude(i, step));
        }
    }
    void wave(Graphics& g, int k, Rectangle<int> a, Colour c) {
        g.setColour(c);
        const float dx = a.getWidth() / (float) jmax(1, (int) peaks[k].size());
        for (size_t i = 0; i < peaks[k].size(); ++i) {
            const float h = jmax(1.0f, jmin(1.0f, peaks[k][i]) * a.getHeight());
            g.fillRect(a.getX() + i * dx, a.getCentreY() - h / 2, jmax(1.0f, dx - 0.5f), h);
        }
    }
    void button(TextButton& b, const String& t, int x, int y, int w, int h) {
        b.setButtonText(t); b.setBounds(x, y, w, h); addAndMakeVisible(b);
    }
    void slider(Slider& s, int x, int y, int w, int h, double lo, double hi, double v) {
        s.setSliderStyle(Slider::LinearHorizontal); s.setTextBoxStyle(Slider::NoTextBox, true, 0, 0);
        s.setRange(lo, hi); s.setValue(v, dontSendNotification); s.setBounds(x, y, w, h); addAndMakeVisible(s);
    }
    void choose(const String& title, const String& filter, bool folder, std::function<void(File)> then) {
        chooser = std::make_unique<FileChooser>(title, File(), filter);
        const int flags = FileBrowserComponent::openMode | (folder ? FileBrowserComponent::canSelectDirectories
                                                                   : FileBrowserComponent::canSelectFiles);
        chooser->launchAsync(flags, [then](const FileChooser& c) { if (c.getResult() != File()) then(c.getResult()); });
    }
    void timerCallback() override {
        shownProgress = p.progress; bar.setVisible(p.busy);
        load.setEnabled(! p.busy); go.setEnabled(! p.busy); exp.setEnabled(! p.busy);
        repaint();
    }
    Processor& p;
    TextButton load, go, exp, clear, mode[4], solo[NumStems], mute[NumStems];
    Slider panKnob[NumStems], vol[NumStems], quality;
    ToggleButton enhanced; ComboBox format;
    double shownProgress = 0; ProgressBar bar { shownProgress };
    std::shared_ptr<const Song> shown; std::vector<float> peaks[NumStems + 1];
    std::unique_ptr<FileChooser> chooser;
};

class Editor : public AudioProcessorEditor {
public:
    explicit Editor(Processor& p) : AudioProcessorEditor(p), canvas(p) {
        setLookAndFeel(&style); addAndMakeVisible(canvas);
        setResizable(true, true); getConstrainer()->setFixedAspectRatio(1672.0 / 941.0);
        setResizeLimits(836, 470, 1672, 941); setSize(1254, 706);
    }
    ~Editor() override { setLookAndFeel(nullptr); }
    void resized() override { canvas.setTransform(AffineTransform::scale(getWidth() / 1672.0f)); }
private:
    Style style; Canvas canvas;
};

AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
