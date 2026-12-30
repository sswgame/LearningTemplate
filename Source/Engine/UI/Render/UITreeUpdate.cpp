#include "pch.h"

#include "Engine/UI/Render/UITreeUpdate.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/UI/Animation/UIStyleTransitionState.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Render/UICanvasPaintState.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleResolver.h"

namespace sw
{
    uint32 UITreeUpdate::update( WidgetTree& tree, const UILayoutContext& context ) const
    {
        if ( _pStyleResolver != nullptr )
        {
            {
                SW_PROFILE_SCOPE( "GT.UI.Animate" );
                (void)UIStyleTransitionState::update( tree, _transitionDeltaTime.count() );
            }
            SW_PROFILE_SCOPE( "GT.UI.Style" );
            const uint32 restyledCount = UIStylePass::update( tree, *_pStyleResolver, _bNavigationMode == SW_TRUE );
            SW_PROFILE_COUNT( "UI.StyleWidgets", restyledCount );
            if ( _bFinishTransitions == SW_TRUE )
                (void)UIStyleTransitionState::update( tree, MathUtil::kMaxFloat );
        }
        SW_PROFILE_SCOPE( "GT.UI.Layout" );
        const uint32 measuredCount = UILayoutPass::update( tree, context );
        SW_PROFILE_COUNT( "UI.LayoutWidgets", measuredCount );
        if ( _pStyleResolver == nullptr )
            UIStylePass::discardDirty( tree ); // 배치가 만든 위젯까지 이번 그리기에 넣는다
        return measuredCount;
    }

    void UITreeUpdate::updateAndPaint( WidgetTree& tree, const UIPaintContext& context, const float2& targetSize, UICanvasOutput& inoutOutput ) const
    {
        const uint32 measuredCount = update( tree, context );
        inoutOutput.paintTree( tree, measuredCount, context, targetSize );
    }
} // namespace sw
