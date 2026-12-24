/**
 * @file HideSeekAvatarComponent.h
 * @brief 숨바꼭질 참가자 한 사람의 상태(스포이트 색 · 자세 · 드러남 · 복제)입니다. 셈은 `HideSeekComponent` 가 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HideSeekComponent;

    /**
     * @class HideSeekAvatarComponent
     * @brief 색 칠하기 · 자세 고정 · 휘파람 · 복제를 쓰는 참가자에게 붙입니다. 몸 색은 같은 오브젝트의 `PaintColorComponent` 입니다.
     */
    REFLECT( Category = "Match", DisplayName = "Hide And Seek Avatar", Tooltip = "Per participant hide and seek state: picked color, locked pose, reveal and clones" )
    class SW_GAME_API HideSeekAvatarComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HideSeekAvatarComponent( GameObject& owner );
        ~HideSeekAvatarComponent() override = default;

        FUNCTION( Watch = "HideSeek.BrushRed", Tooltip = "Red of the color picked by the eyedropper on target" )
        float32 getBrushRed() const { return _brush._x; }
        FUNCTION( Watch = "HideSeek.Clones", Tooltip = "Standing clones of target" )
        int32 getCloneCount() const { return static_cast<int32>( _listClone.size() ); }
        /** @brief 0 이면 풀린 자세, 아니면 고정한 자세 번호입니다. */
        int32 getPose() const { return _pose; }

    private:
        friend class HideSeekComponent;
        friend class HideSeekNetSessionComponent;

        PROPERTY( Category = "Hide And Seek", DisplayName = "Pose Scales", Tooltip = "Body scale multiplier of each locked pose; empty means no pose" )
        vector<float3> _listPoseScale{};

        PROPERTY( RuntimeState )
        float3 _brush{ 1.0f, 1.0f, 1.0f };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Pose", Tooltip = "Runtime, 0 free, else locked pose number" )
        int32 _pose{ 0 };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Color Match", Tooltip = "Runtime, 1 when the body color matches the nearest surface" )
        int32 _colorMatch{ 0 };
        PROPERTY( RuntimeState, Category = "Hide And Seek", DisplayName = "Revealed", Tooltip = "Runtime, 1 while the position is shown" )
        int32 _revealed{ 0 };
        PROPERTY( RuntimeState )
        float32 _quietElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _revealLeft{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _cloneCooldownLeft{ 0.0f };
        PROPERTY( RuntimeState )
        vector<uint64> _listClone{};
        PROPERTY( RuntimeState )
        uint32 _pendingActions{ 0 }; ///< 다음 걸음이 처리할 버튼(`HideSeekComponent` 의 비트)
        // 자세를 풀 때 되돌릴 값이다.
        PROPERTY( RuntimeState )
        float3 _freeScale{ 1.0f, 1.0f, 1.0f };
        PROPERTY( RuntimeState )
        float32 _freeWalkSpeed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _freeSprintSpeed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _freeJumpSpeed{ 0.0f };
    };
} // namespace sw
