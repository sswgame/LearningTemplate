/**
 * @file MountInteractionComponent.h
 * @brief 탑승자 쪽 타기 버튼입니다. 폰의 의도 버튼(`Interact`)이 발동하면 가까운 빈 좌석에 탑니다. 승객석에 앉아 있으면 같은 버튼으로 내립니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/Component.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MountInteractionComponent
     * @brief 탑승자 폰 오브젝트에 붙습니다. PrePhysics 틱에서 폰의 의도만 읽고(InputMap 은 읽지 않음), 타기와 내리기는 틱 뒤로 미룹니다(`executeOrDeferPostTick`).
     * @details 운전석에서 내리는 것은 탈것 쪽(`VehicleExitComponent`)이 처리한다. 빙의가 탈것에 있기 때문이다. 플레이어든 AI 든 같은 버튼 의도로 탄다.
     *          상호작용 프레임워크(`Interaction/`)의 프롬프트와 길게 누르기로 옮기는 일은 후보 절에 있다.
     */
    REFLECT( Category = "Vehicle", DisplayName = "Mount Interaction", Tooltip = "Rider side: the Interact intent button gets on the nearest free seat (or off a passenger seat)" )
    class SW_GAME_API MountInteractionComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        MountInteractionComponent();
        ~MountInteractionComponent() override = default;

        /** @brief 버튼 이름의 인덱스를 찾고 PrePhysics 에서 틱합니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        /** @brief 틱 뒤에 실행합니다. 앉아 있지 않으면 가까운 빈 좌석에 타고, 승객석에 앉아 있으면 내립니다. */
        void toggleMount();

    private:
        PROPERTY( Required, Category = "Vehicle", DisplayName = "Interact Button", Tooltip = "Intent button that gets on or off" )
        hashed_string _interactButton{};

        PROPERTY( Transient )
        optional<int32> _interactIndex;
    };
} // namespace sw
