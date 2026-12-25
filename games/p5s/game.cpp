// Persona 5 Strikers target scaffold.
//
// This target intentionally contains no P5R hooks or guessed offsets. P5S needs its own
// dump analysis, imports, renderer behaviour, and version-specific glue before it can boot.
#include <nx/game.h>

namespace nx::game {

// The exact program ID and build ID must be filled from the owner's legal P5S Switch dump.
// Keeping them unset lets the shared runtime build the target without pretending that an
// unanalysed P5S version is supported.
const Info kInfo = {"p5s", "Persona 5 Strikers", 0, "io.github.persona5recomp.p5s", "private/p5s", 0, nullptr};

void after_init() {
    // TODO(p5s): install P5S-specific hooks after the first analysed build is selected.
}

void renderer_start() {
    // TODO(p5s): confirm whether the P5S Switch build uses NVN in the same way as P5R.
}

void first_frame() {
    // TODO(p5s): add first-frame fixes only after a P5S frame is rendered.
}

}  // namespace nx::game
