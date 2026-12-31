#include "pch.h"

#include "Editor/Shell/GUI/Panel/Model/EditorPanelIdleCounter.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Platform/Window/FramePacer.h"

namespace sw::editor
{
    namespace
    {
        // 앱 루프는 조용한 프레임이 `kEditorIdleStabilityFrames` 만큼 이어지면 잠든다. 그때까지의 프레임을 모두 새로 그려, 낡은 패널을 화면에 둔 채 잠들지 않는다.
        constexpr uint32 kQuietFrameCountToKeep = FramePacer::kEditorIdleStabilityFrames + 1;
    } // namespace

    EditorPanelIdleCounter::EditorPanelIdleCounter()
        : _last{}
        , _quietFrameCount{ 0 }
    {
    }

    void EditorPanelIdleCounter::beginFrame( const Inputs& inputs )
    {
        const bool bChanged = inputs._bInteracting || inputs._focusedWindowID != _last._focusedWindowID || inputs._fontTextureID != _last._fontTextureID;
        _quietFrameCount    = bChanged ? 0 : MathUtil::min( _quietFrameCount + 1, kQuietFrameCountToKeep );
        _last               = inputs;
    }

    bool EditorPanelIdleCounter::canKeepContent() const
    {
        return _quietFrameCount >= kQuietFrameCountToKeep;
    }
} // namespace sw::editor
