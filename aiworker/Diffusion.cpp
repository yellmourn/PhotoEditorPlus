#include "Tasks.h"

namespace Ai {

Result Worker::generate(Job& job)
{
    Q_UNUSED(job);
    Result r;
    r.error = "Generative Fill isn't ready yet.";
    return r;
}

} // namespace Ai
