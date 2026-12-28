#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

using APVTS = juce::AudioProcessorValueTreeState;
static constexpr int numLayers = 6;
static constexpr double maxSeconds = 30.0;

struct Layer
{
    juce::AudioBuffer<float> audio;
    int length = 0, pos = 0;   // length 0 = empty
    float gain = 1.0f;
    double lfo = 0;
};

class Looper : public juce::AudioProcessor
{
public:
    Looper() : AudioProcessor (BusesProperties()
                   .withInput  ("In",  juce::AudioChannelSet::stereo(), true)
                   .withOutput ("Out", juce::AudioChannelSet::stereo(), true)),
               state (*this, nullptr, "state", layout()) {}

    static APVTS::ParameterLayout layout()
    {
        APVTS::ParameterLayout l;
        auto toggle = [&l] (const char* id, const char* name)
        {
            l.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { id, 1 }, name, false));
        };
        auto knob = [&l] (const char* id, const char* name, float hi, float def)
        {
            l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { id, 1 }, name,
                       juce::NormalisableRange<float> (0.0f, hi), def));
        };
        toggle ("record", "Record");
        toggle ("clear",  "Clear All");
        knob ("spread", "Loop Spread",   1.0f, 0.5f);
        knob ("fade",   "Fade Per Pass", 1.0f, 0.2f);
        knob ("drift",  "Tape Drift",    1.0f, 0.3f);
        knob ("echo",   "Echo Feedback", 0.9f, 0.3f);
        knob ("space",  "Space",         1.0f, 0.6f);
        knob ("loops",  "Loop Level",    1.0f, 0.8f);
        knob ("dry",    "Dry Level",     1.0f, 1.0f);
        return l;
    }

    float get (const char* id) const { return state.getRawParameterValue (id)->load(); }

    void prepareToPlay (double rate, int blockSize) override
    {
        sr = rate;
        for (auto& l : layers) { l.audio.setSize (2, (int) (sr * maxSeconds)); l.length = 0; }
        wet.setSize (2, blockSize);
        delay.setSize (2, (int) (sr * 2.0));
        delay.clear();
        writePos = next = recPos = 0;
        recording = false;
        wasClear = get ("clear") > 0.5f;
        reverb.setSampleRate (sr);
        reverb.reset();
    }
    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& b) const override
    {
        const auto in = b.getMainInputChannelSet();
        return b.getMainOutputChannelSet() == juce::AudioChannelSet::stereo()
            && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
    }

    void finishTake()
    {
        recording = false;
        auto& l = layers[(size_t) next];
        if (recPos < (int) (sr * 0.25)) { l.length = 0; return; }   // ignore accidental taps
        l.length = recPos;
        l.pos = 0;
        l.gain = 1.0f;
        l.lfo = next * 1.7;
        next = (next + 1) % numLayers;   // the oldest layer is replaced next
    }

    void render (const float* inL, const float* inR, int start, int end)
    {
        const bool wanted = get ("record") > 0.5f;
        if (wanted && ! recording)
        {
            recording = true;
            recPos = 0;
            layers[(size_t) next].length = 0;
        }
        else if (! wanted && recording) finishTake();

        const float gaps[numLayers] = { 2.3f, 3.7f, 5.3f, 7.1f, 8.9f, 11.3f };
        const float spread = get ("spread"), fade = get ("fade"), drift = get ("drift");
        const int edge = (int) (sr * 0.03);

        for (int i = start; i < end; ++i)
        {
            float a = 0, b = 0;
            if (recording)
            {
                auto& r = layers[(size_t) next].audio;
                r.setSample (0, recPos, inL[i]);
                r.setSample (1, recPos, inR[i]);
                if (++recPos >= r.getNumSamples())
                {
                    finishTake();
                    state.getParameter ("record")->setValueNotifyingHost (0.0f);
                }
            }

            for (int k = 0; k < numLayers; ++k)
            {
                auto& l = layers[(size_t) k];
                if (l.length == 0) continue;
                if (l.pos < l.length)
                {
                    l.lfo += 2.0 * juce::MathConstants<double>::pi * 0.3 / sr;
                    const double at = juce::jlimit (0.0, (double) (l.length - 2),
                                          l.pos + drift * 0.002 * sr * std::sin (l.lfo));
                    const int n = (int) at;
                    const float f = (float) (at - n);
                    const float g = l.gain * juce::jmin (1.0f, l.pos / (float) edge,
                                                         (l.length - l.pos) / (float) edge);
                    const auto* x = l.audio.getReadPointer (0);
                    const auto* y = l.audio.getReadPointer (1);
                    a += g * (x[n] + f * (x[n + 1] - x[n]));
                    b += g * (y[n] + f * (y[n + 1] - y[n]));
                }
                // silence after each phrase differs per layer, so they drift apart
                if (++l.pos >= l.length + (int) (spread * gaps[k] * sr))
                {
                    l.pos = 0;
                    l.gain *= 1.0f - 0.3f * fade;
                }
            }
            wet.setSample (0, i, a);
            wet.setSample (1, i, b);
        }
    }

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
    {
        juce::ScopedNoDenormals noDenormals;
        const int total = buffer.getNumSamples();
        if (getTotalNumInputChannels() == 1) buffer.copyFrom (1, 0, buffer, 0, 0, total);
        wet.setSize (2, total, false, false, true);

        const bool clear = get ("clear") > 0.5f;
        if (clear != wasClear)   // either direction of the switch clears
        {
            for (auto& l : layers) l.length = 0;
            delay.clear();
            reverb.reset();
            recPos = next = 0;
            wasClear = clear;
        }

        auto* left = buffer.getWritePointer (0);
        auto* right = buffer.getWritePointer (1);
        int pos = 0;
        for (const auto event : midi)
        {
            const auto m = event.getMessage();
            if (! (m.isController() && m.getControllerNumber() == 67)) continue;
            const bool down = m.getControllerValue() >= 64;
            if (down && ! pedalDown)
            {
                const int at = juce::jlimit (pos, total, event.samplePosition);
                render (left, right, pos, at);
                pos = at;
                state.getParameter ("record")->setValueNotifyingHost (get ("record") > 0.5f ? 0.0f : 1.0f);
            }
            pedalDown = down;
        }
        render (left, right, pos, total);

        const int size = delay.getNumSamples();
        const int time = (int) (sr * 0.73);
        const float fb = get ("echo");
        for (int c = 0; c < 2; ++c)
        {
            auto* d = delay.getWritePointer (c);
            auto* w = wet.getWritePointer (c);
            for (int i = 0, p = writePos; i < total; ++i, p = (p + 1) % size)
            {
                const float out = d[(p - time + size) % size];
                d[p] = w[i] + out * fb;
                w[i] += out * 0.5f;
            }
        }
        writePos = (writePos + total) % size;

        const float space = get ("space");
        juce::Reverb::Parameters params;
        params.roomSize = 0.7f + 0.28f * space;
        params.wetLevel = 0.4f * space;
        params.dryLevel = 0.5f * (1.0f - 0.5f * space);
        reverb.setParameters (params);
        reverb.processStereo (wet.getWritePointer (0), wet.getWritePointer (1), total);

        buffer.applyGain (get ("dry"));
        for (int c = 0; c < 2; ++c) buffer.addFrom (c, 0, wet, c, 0, total, get ("loops"));
    }

    juce::AudioProcessorEditor* createEditor() override { return new juce::GenericAudioProcessorEditor (*this); }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "Driftloops FX"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 60.0; }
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
        state.getParameter ("record")->setValueNotifyingHost (0.0f);
    }

private:
    APVTS state;
    std::array<Layer, numLayers> layers;
    juce::AudioBuffer<float> wet, delay;
    juce::Reverb reverb;
    int writePos = 0, next = 0, recPos = 0;
    double sr = 44100.0;
    bool recording = false, pedalDown = false, wasClear = false;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Looper(); }
