#include <juce_audio_utils/juce_audio_utils.h>

using APVTS = juce::AudioProcessorValueTreeState;

struct Sound : juce::SynthesiserSound {
    bool appliesToNote (int) override { return true; }
    bool appliesToChannel (int) override { return true; }
};

struct Voice : juce::SynthesiserVoice {
    APVTS& p;
    double phase = 0, inc = 0, t = 0;
    float vel = 0, rel = 1, relMul = 0;
    int type = 0; bool bass = false, released = false;
    explicit Voice (APVTS& s) : p (s) {}
    float get (const char* id) const { return p.getRawParameterValue (id)->load(); }
    bool canPlaySound (juce::SynthesiserSound*) override { return true; }

    void startNote (int note, float v, juce::SynthesiserSound*, int) override {
        type = (int) get ("sound");
        bass = type == 5 || (get ("bass") > 0.5f && note < 48);
        inc = juce::MidiMessage::getMidiNoteInHertz (note) / getSampleRate();
        phase = t = 0; vel = v; rel = 1; released = false;
    }
    void stopNote (float, bool tail) override {
        if (! tail) { clearCurrentNote(); return; }
        released = true;
        relMul = (float) std::exp (-6.9 / (get ("release") * getSampleRate()));
    }
    void pitchWheelMoved (int) override {}
    void controllerMoved (int, int) override {}

    void renderNextBlock (juce::AudioBuffer<float>& out, int start, int n) override {
        if (! isVoiceActive()) return;
        const double tau = juce::MathConstants<double>::twoPi, sr = getSampleRate();
        const float attack = get ("attack");
        for (int i = start; i < start + n; ++i) {
            const double x = tau * phase;
            double s, decay;
            if (bass) {                      // 808 con caida de tono
                s = type == 5 ? std::tanh (5.0 * std::sin (x) + 0.8 * std::sin (2 * x))
                              : std::tanh (2.5 * std::sin (x));
                decay = std::exp (-t / 1.4);
            } else if (type == 0) {          // piano brillante (FM)
                s = std::sin (x + 2.2 * std::exp (-t * 4) * std::sin (x))
                  + 0.25 * std::exp (-t * 9) * std::sin (4 * x);
                decay = std::exp (-t / 1.2);
            } else if (type == 1) {          // piano oscuro lo-fi, desafinado
                const double wob = 0.6 * std::sin (tau * 4.5 * t);
                s = std::sin (x + 0.9 * std::exp (-t * 3) * std::sin (x) + 0.15 * wob)
                  + 0.3 * std::sin (2.006 * x);
                decay = std::exp (-t / 0.9);
            } else if (type == 3) {          // teclas suaves y anchas de la intro
                s = 0.7 * std::sin (x) + 0.35 * std::sin (2.003 * x) + 0.2 * std::sin (3 * x)
                  + 0.1 * std::sin (4.01 * x);
                decay = std::exp (-t / 2.0);
            } else if (type == 4) {          // lead agudo con vibrato
                const double vib = 0.35 * std::min (1.0, t * 4) * std::sin (tau * 5.5 * t);
                s = std::tanh (1.8 * std::sin (x + vib + 0.8 * std::sin (x + vib)));
                decay = 1.0;                 // se sostiene mientras pulsas
            } else {                         // campana
                s = std::sin (x + 3.0 * std::exp (-t * 2) * std::sin (3.5 * x));
                decay = std::exp (-t / 1.0);
            }
            const float env = (float) (decay * std::min (1.0, t / attack)) * rel;
            const float y = (float) s * env * vel * (bass ? 0.4f : 0.22f);
            for (int c = 0; c < out.getNumChannels(); ++c) out.addSample (c, i, y);

            const double drop = bass ? 1.0 + 1.5 * std::exp (-t * 35) : 1.0;
            phase += inc * drop;  // sin reiniciar la fase: evita perder precision en senos no enteros
            t += 1.0 / sr;
            if (released) rel *= relMul;
            if (rel < 0.001f || (t > attack && decay < 0.001)) { clearCurrentNote(); break; }
        }
    }
};

static APVTS::ParameterLayout layout() {
    using F = juce::AudioParameterFloat;
    APVTS::ParameterLayout l;
    l.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "sound", 1 }, "Sonido",
               juce::StringArray { "Piano brillante", "Piano lo-fi", "Campana", "Avenger Intro", "Avenger Lead", "Avenger 808" }, 0));
    l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "bass", 1 }, "808 (bajo C3)", true));
    auto add = [&] (const char* id, const char* name, float lo, float hi, float def, float skew) {
        l.add (std::make_unique<F> (juce::ParameterID { id, 1 }, name,
                                    juce::NormalisableRange<float> (lo, hi, 0.0f, skew), def));
    };
    add ("attack", "Ataque", 0.001f, 0.5f, 0.003f, 0.4f);
    add ("release", "Release", 0.05f, 3.0f, 0.4f, 0.5f);
    add ("cutoff", "Filtro", 300.0f, 18000.0f, 9000.0f, 0.3f);
    add ("drive", "Saturacion", 1.0f, 8.0f, 2.0f, 1.0f);
    add ("reverb", "Reverb", 0.0f, 1.0f, 0.3f, 1.0f);
    add ("gain", "Volumen", 0.0f, 1.0f, 0.7f, 1.0f);
    return l;
}

struct Processor : juce::AudioProcessor {
    APVTS state { *this, nullptr, "STATE", layout() };
    juce::Synthesiser synth;
    juce::Reverb reverb;
    juce::IIRFilter filters[2];

    Processor() : AudioProcessor (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)) {
        for (int i = 0; i < 16; ++i) synth.addVoice (new Voice (state));
        synth.addSound (new Sound());
    }
    float get (const char* id) const { return state.getRawParameterValue (id)->load(); }
    void prepareToPlay (double sr, int) override {
        synth.setCurrentPlaybackSampleRate (sr);
        reverb.setSampleRate (sr); reverb.reset();
        for (auto& f : filters) f.reset();
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& b) const override {
        return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }
    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi) override {
        juce::ScopedNoDenormals noDenormals;
        buf.clear();
        const int n = buf.getNumSamples();
        synth.renderNextBlock (buf, midi, 0, n);
        const float drive = get ("drive");
        const auto coeffs = juce::IIRCoefficients::makeLowPass (getSampleRate(),
                                juce::jmin ((double) get ("cutoff"), getSampleRate() * 0.45));
        for (int c = 0; c < 2; ++c) {
            auto* d = buf.getWritePointer (c);
            for (int i = 0; i < n; ++i) d[i] = std::tanh (d[i] * drive) / std::sqrt (drive);
            filters[c].setCoefficients (coeffs);
            filters[c].processSamples (d, n);
        }
        juce::Reverb::Parameters r;
        r.roomSize = 0.75f; r.wetLevel = get ("reverb") * 0.5f; r.dryLevel = 0.8f; r.width = 1.0f;
        reverb.setParameters (r);
        reverb.processStereo (buf.getWritePointer (0), buf.getWritePointer (1), n);
        buf.applyGain (get ("gain"));
    }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Phonk Keys"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& d) override {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary (*xml, d);
    }
    void setStateInformation (const void* d, int size) override {
        if (auto xml = getXmlFromBinary (d, size)) state.replaceState (juce::ValueTree::fromXml (*xml));
    }
};

struct Editor : juce::AudioProcessorEditor {
    juce::ComboBox sound;
    juce::ToggleButton bass { "808 (notas bajo C3)" };
    juce::Slider knobs[6];
    juce::Label labels[6];
    std::unique_ptr<APVTS::ComboBoxAttachment> soundAtt;
    std::unique_ptr<APVTS::ButtonAttachment> bassAtt;
    std::unique_ptr<APVTS::SliderAttachment> atts[6];

    explicit Editor (Processor& p) : AudioProcessorEditor (p) {
        const char* ids[] { "attack", "release", "cutoff", "drive", "reverb", "gain" };
        sound.addItemList ({ "Piano brillante", "Piano lo-fi", "Campana", "Avenger Intro", "Avenger Lead", "Avenger 808" }, 1);
        soundAtt = std::make_unique<APVTS::ComboBoxAttachment> (p.state, "sound", sound);
        bassAtt = std::make_unique<APVTS::ButtonAttachment> (p.state, "bass", bass);
        addAndMakeVisible (sound); addAndMakeVisible (bass);
        for (int i = 0; i < 6; ++i) {
            auto& k = knobs[i];
            k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            k.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            k.setColour (juce::Slider::rotarySliderFillColourId, juce::Colour (0xff39ff88));
            atts[i] = std::make_unique<APVTS::SliderAttachment> (p.state, ids[i], k);
            labels[i].setText (p.state.getParameter (ids[i])->getName (20), juce::dontSendNotification);
            labels[i].setJustificationType (juce::Justification::centred);
            addAndMakeVisible (k); addAndMakeVisible (labels[i]);
        }
        setSize (600, 260);
    }
    void paint (juce::Graphics& g) override {
        g.fillAll (juce::Colour (0xff14101f));
        g.setColour (juce::Colour (0xffffd60a));
        g.setFont (juce::Font (juce::FontOptions (30.0f, juce::Font::bold)));
        g.drawText ("PHONK KEYS", 20, 15, 260, 40, juce::Justification::centredLeft);
    }
    void resized() override {
        sound.setBounds (390, 20, 190, 30);
        bass.setBounds (390, 60, 190, 30);
        for (int i = 0; i < 6; ++i) {
            knobs[i].setBounds (10 + i * 97, 110, 95, 95);
            labels[i].setBounds (10 + i * 97, 210, 95, 25);
        }
    }
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
