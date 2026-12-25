// the SSE2 copy of the Analysis projections for the XP build (see sse2_bridge.h). Compiled with /arch:SSE2, no /GL.
#define MIDIBN_SSE2_COPY 1
#define midibn midibn_sse2
#include "../analysis/workload_analysis.cpp"
#include "sse2_bridge.h"

void midibn_ia32_bridge::project_configured_sse2(const void* song, void* result, const void* configuration,
    int64_t bucketMicroseconds, const void* control)
{
    namespace a = midibn_sse2::analysis;
    try {
        a::project_configured(*static_cast<const a::AnalysisSong*>(song), *static_cast<a::WorkloadAnalysis*>(result),
            *static_cast<const a::AnalysisConfiguration*>(configuration), bucketMicroseconds,
            *static_cast<const a::AnalysisControl*>(control));
    } catch (const midibn_sse2::models::ModelException& e) {
        rethrow_model_exception(&e);
    }
}
