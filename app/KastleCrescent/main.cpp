// SPDX-License-Identifier: MIT
// Kastle Crescent entry point (follows the SDK Template app).
#include "common/core/Kastle2.hpp"
#include "apps/KastleCrescent/AppKastleCrescent.hpp"

using namespace kastle2;

AppKastleCrescent app;

static void process_audio(q15_t *input, q15_t *output, size_t size)
{
    app.AudioLoop(input, output, size);
}

static void second_core()
{
    app.SecondCoreWorker(); // the global reverb (never returns)
}

static void midi_callback(midi::Message *msg)
{
    app.MidiCallback(msg);
}

int main()
{
    Kastle2::Init();
    Kastle2::RegisterApp(&app);
    app.Init();
    Kastle2::StartSecondCore(second_core);
    Kastle2::StartAudio(process_audio);
    Kastle2::SetAppMidiCallback(midi_callback);
    while (true)
    {
        Kastle2::ReadInputs();
        app.UiLoop();
    }
    return 0;
}
