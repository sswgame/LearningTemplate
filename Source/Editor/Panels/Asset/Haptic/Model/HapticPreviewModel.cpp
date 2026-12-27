#include "pch.h"

#include "Editor/Panels/Asset/Haptic/Model/HapticPreviewModel.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/Feedback/HapticEffectDef.h"
#include "Engine/Platform/Input/InputSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct HapticPreviewModelInternal
        {
            /** @brief 미리 보기를 낼 0 번 패드입니다. 입력이 없는 실행(단위 테스트)이면 nullptr 입니다. */
            static GamepadDevice* findPad()
            {
                InputSubsystem* const pInput = editor::findSubsystem<InputSubsystem>();
                return pInput != nullptr ? pInput->getGamepad( 0 ) : nullptr;
            }
        };
    } // namespace

    HapticPreviewModel::HapticPreviewModel()
        : _pEffect{}
        , _time{ 0.0f }
    {
    }

    void HapticPreviewModel::play( const HapticEffectDef& effect )
    {
        stop();
        _pEffect = make_shared<HapticEffectDef>( effect );
        _time    = 0.0f;
        if ( GamepadDevice* const pPad = HapticPreviewModelInternal::findPad() )
            (void)pPad->playHaptic( _pEffect ); // 진동을 내지 못하는 패드여도 창은 재생 자리를 보인다
    }

    void HapticPreviewModel::stop()
    {
        if ( _pEffect == nullptr )
            return;
        _pEffect.reset();
        _time = 0.0f;
        if ( GamepadDevice* const pPad = HapticPreviewModelInternal::findPad() )
            pPad->stopVibration();
    }

    void HapticPreviewModel::advance( float32 deltaSeconds )
    {
        if ( _pEffect == nullptr )
            return;
        _time += deltaSeconds;
        const bool bEnded = _pEffect->_loopMode == LoopMode::Once && _time >= _pEffect->getDuration().toSecondsFloat32();
        if ( bEnded )
        {
            // 패드의 재생은 스스로 끝난다(`HapticPlayback::advance`) — 여기서 끄면 게임이 겹쳐 낸 진동까지 끊는다
            _pEffect.reset();
            _time = 0.0f;
        }
    }

    float32 HapticPreviewModel::computeCurveRatio() const
    {
        const float32 duration = _pEffect != nullptr ? _pEffect->getDuration().toSecondsFloat32() : 0.0f;
        if ( duration <= 0.0f )
            return 0.0f;
        const float32 cycle = _time / duration;
        if ( _pEffect->_loopMode == LoopMode::Once )
            return MathUtil::min( cycle, 1.0f );
        if ( _pEffect->_loopMode == LoopMode::Loop )
            return MathUtil::fmod( cycle, 1.0f );
        const float32 roundTrip = MathUtil::fmod( cycle, 2.0f );
        return roundTrip > 1.0f ? 2.0f - roundTrip : roundTrip;
    }
} // namespace sw::editor
