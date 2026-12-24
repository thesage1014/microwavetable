#include "PluginProcessor.h"
#include <cstdio>
using namespace juce;
int main()
{
    ScopedJuceInitialiser_GUI init;
    for (int nTri : { 1000, 4600, 15400, 60000, 200000 })
    {
        MicrowaveProcessor p; p.setPlayConfigDetails (0, 2, 48000, 256); p.prepareToPlay (48000, 256);
        std::vector<float> raw; Random r (nTri);
        for (int i = 0; i < nTri * 9; ++i) raw.push_back (r.nextFloat() * 2 - 1);
        p.setMesh (raw, 'y', "BIG", "");
        MemoryBlock st; p.getStateInformation (st);
        MicrowaveProcessor q; q.setPlayConfigDetails (0, 2, 48000, 256); q.prepareToPlay (48000, 256);
        q.setStateInformation (st.getData(), (int) st.getSize());
        const bool same = q.getMesh().raw == raw && q.getMesh().name == "BIG" && q.getMesh().up == 'y';
        { auto m = q.getMesh(); std::printf ("   restored: %zu floats, name %s, up %c, equal %d\n", m.raw.size(), m.name.toRawUTF8(), m.up, (int) (m.raw == raw)); }
        std::printf ("%7d tris  %8zu floats  state %8zu bytes  restored %s\n", nTri, raw.size(), st.getSize(), same ? "OK" : "FAILED");
    }
}
