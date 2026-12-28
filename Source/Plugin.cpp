#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

using APVTS = juce::AudioProcessorValueTreeState;

struct Voice
{
    bool active = false;
    int note = 0;
    double p1 = 0, p2 = 0, pm = 0, lfo = 0;
    float env = 0, vel = 0, pan = 0.5f, low = 0;
    int hold = 0;   // samples left before release
};

struct Loop
{
    bool on = false, keyDown = false, sustained = false;
    float vel = 0;
    int countdown = 0;
};

class Driftloops : public juce::AudioProcessor
{
public:
    Driftloops() : AudioProcessor (BusesProperties().withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
                   state (*this, nullptr, "state", layout()) {}

    static APVTS::ParameterLayout layout()
    {
        APVTS::ParameterLayout l;
        auto add = [&l] (const char* id, const char* name, float lo, float hi, float def)
        {
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, name,
                       juce::NormalisableRange<float> (lo, hi), def));
        };
        l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { "latch", 1 }, "Latch Loops", true));
        add ("period",  "Loop Length (s)",  4.0f, 40.0f, 17.0f);
        add ("spread",  "Loop Spread",      0.0f, 1.0f,  0.5f);
        add ("length",  "Note Length (s)",  0.5f, 15.0f, 5.0f);
        add ("attack",  "Attack (s)",       0.01f, 8.0f, 2.0f);
        add ("release", "Release (s)",      0.1f, 15.0f, 6.0f);
        add ("glass",   "Glass",            0.0f, 1.0f,  0.25f);
        add ("tone",    "Tone",             0.0f, 1.0f,  0.5f);
        add ("drift",   "Tape Drift",       0.0f, 1.0f,  0.3f);
        add ("echo",    "Echo Feedback",    0.0f, 0.9f,  0.55f);
        add ("space",   "Space",            0.0f, 1.0f,  0.7f);
        add ("level",   "Level",            0.0f, 1.0f,  0.6f);
        return l;
    }

    float get (const char* id) const { return state.getRawParameterValue (id)->load(); }

    void prepareToPlay (double rate, int) override
    {
        sr = rate;
        delay.setSize (2, (int) (sr * 2.0));
        delay.clear();
        writePos = 0;
        damp[0] = damp[1] = 0;
        reverb.setSampleRate (sr);
        reverb.reset();
        voices.fill ({});
        loops.fill ({});
    }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& b) const override
    {
        return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
    }

    void trigger (int note, float vel)
    {
        Voice* v = &voices[0];
        for (auto& c : voices)
        {
            if (! c.active) { v = &c; break; }
            if (c.env < v->env) v = &c;   // steal the quietest
        }
        const float old = v->active ? v->env : 0.0f;
        *v = {};
        v->active = true;
        v->note = note;
        v->vel = vel;
        v->env = old;
        v->pan = 0.2f + 0.6f * random.nextFloat();
        v->lfo = random.nextDouble() * juce::MathConstants<double>::twoPi;
        v->hold = (int) (get ("length") * sr);
    }

    // Each pitch gets its own unrelated cycle, so the loops never line up the same way twice.
    int periodFor (int note) const
    {
        const double offset = std::fmod (note * 0.6180339887, 1.0) - 0.5;
        return (int) (get ("period") * (1.0 + offset * get ("spread")) * sr);
    }

    void handle (const juce::MidiMessage& m)
    {
        if (m.isNoteOn())
        {
            auto& l = loops[(size_t) m.getNoteNumber()];
            if (get ("latch") > 0.5f && l.on) { l.on = false; return; }
            l = { true, true, false, m.getFloatVelocity(), periodFor (m.getNoteNumber()) };
            trigger (m.getNoteNumber(), l.vel);
        }
        else if (m.isNoteOff())
        {
            auto& l = loops[(size_t) m.getNoteNumber()];
            l.keyDown = false;
            l.sustained = pedal;
        }
        else if (m.isSustainPedalOn())  pedal = true;
        else if (m.isSustainPedalOff())
        {
            pedal = false;
            for (auto& l : loops) l.sustained = false;
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
        {
            loops.fill ({});
            for (auto& v : voices) v.hold = 0;
        }
    }

    void render (float* left, float* right, int start, int end)
    {
        const float attack  = (float) (1.0 / (get ("attack") * sr));
        const float release = (float) std::exp (-5.0 / (get ("release") * sr));
        const float glass = get ("glass"), drift = get ("drift");
        const float cutoff = 0.03f + 0.5f * get ("tone") * get ("tone");
        const bool latch = get ("latch") > 0.5f;
        const double twoPi = juce::MathConstants<double>::twoPi;

        for (int i = start; i < end; ++i)
        {
            for (int n = 0; n < 128; ++n)
            {
                auto& l = loops[(size_t) n];
                if (! l.on) continue;
                if (! latch && ! l.keyDown && ! l.sustained) { l.on = false; continue; }
                if (--l.countdown <= 0) { l.countdown = periodFor (n); trigger (n, l.vel); }
            }

            float a = 0, b = 0;
            for (auto& v : voices)
            {
                if (! v.active) continue;
                if (v.hold > 0) { --v.hold; v.env = juce::jmin (1.0f, v.env + attack); }
                else
                {
                    v.env *= release;
                    if (v.env < 0.0001f) { v.active = false; continue; }
                }

                v.lfo += twoPi * 0.23 / sr;
                const double hz = juce::MidiMessage::getMidiNoteInHertz (v.note)
                                    * (1.0 + 0.004 * drift * std::sin (v.lfo));
                v.p1 += twoPi * hz / sr;
                v.p2 += twoPi * hz * 1.003 / sr;
                v.pm += twoPi * hz * 3.5 / sr;
                const double fm = glass * 1.5 * v.env * std::sin (v.pm);
                const float raw = (float) (std::sin (v.p1 + fm) + 0.6 * std::sin (v.p2)) * v.env * v.vel * 0.18f;
                v.low += cutoff * (raw - v.low);
                a += v.low * std::cos (v.pan * juce::MathConstants<float>::halfPi);
                b += v.low * std::sin (v.pan * juce::MathConstants<float>::halfPi);
            }
            left[i] = a;
            right[i] = b;
        }
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        buffer.clear();
        auto* left = buffer.getWritePointer (0);
        auto* right = buffer.getWritePointer (1);
        const int total = buffer.getNumSamples();

        int pos = 0;
        for (const auto event : midi)
        {
            const int at = juce::jlimit (pos, total, event.samplePosition);
            render (left, right, pos, at);
            handle (event.getMessage());
            pos = at;
        }
        render (left, right, pos, total);

        // ping-pong echo that darkens on each repeat
        const int size = delay.getNumSamples();
        const int time = (int) (sr * 0.73);
        const float fb = get ("echo");
        auto* dl = delay.getWritePointer (0);
        auto* dr = delay.getWritePointer (1);
        for (int i = 0; i < total; ++i)
        {
            const int read = (writePos - time + size) % size;
            damp[0] += 0.35f * (dl[read] - damp[0]);
            damp[1] += 0.35f * (dr[read] - damp[1]);
            dl[writePos] = left[i] + damp[1] * fb;
            dr[writePos] = right[i] + damp[0] * fb;
            left[i] += damp[0] * 0.6f;
            right[i] += damp[1] * 0.6f;
            writePos = (writePos + 1) % size;
        }

        const float space = get ("space");
        juce::Reverb::Parameters p;
        p.roomSize = 0.7f + 0.28f * space;
        p.damping = 0.5f;
        p.wetLevel = 0.4f * space;
        p.dryLevel = 0.5f * (1.0f - 0.5f * space);
        p.width = 1.0f;
        reverb.setParameters (p);
        reverb.processStereo (left, right, total);
        buffer.applyGain (get ("level"));
    }

    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor (*this); }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Driftloops"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 30.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& d) override
    {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary (*xml, d);
    }
    void setStateInformation (const void* data, int bytes) override
    {
        if (auto xml = getXmlFromBinary (data, bytes)) state.replaceState (juce::ValueTree::fromXml (*xml));
    }

private:
    APVTS state;
    std::array<Voice, 64> voices;
    std::array<Loop, 128> loops;
    juce::AudioBuffer<float> delay;
    juce::Reverb reverb;
    juce::Random random;
    float damp[2] {};
    int writePos = 0;
    double sr = 44100.0;
    bool pedal = false;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Driftloops(); }
