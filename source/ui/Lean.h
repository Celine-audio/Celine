#pragma once

/*
    LEAN, the look this plugin shares with AURA, PHONICS and GALLERY, lives in the house kit
    (CelineUI/Lean): the typography, the controls, the windows and the update prompts. This
    brings it into `Ui`, the namespace the plugin's own interface is written in, so a LEAN
    control reads `Ui::ParameterBox` here as it does in the others.
*/
#include <CelineUI/Lean/Controls.h>
#include <CelineUI/Lean/Style.h>
#include <CelineUI/UpdatePrompts.h>
#include <CelineUI/Lean/Windows.h>

namespace Ui
{
    using namespace Celine::Lean;
}
