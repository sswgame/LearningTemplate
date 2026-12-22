/**
 * @file GimmickPlateSystem.h
 * @brief 기믹(`GimmickComponent`)의 압력판 무게 사본을 한 곳에서 한 번에 받는 프레임 시스템입니다(`ComponentFrameSystem`).
 * @details 사본은 겹친 오브젝트(같은 그룹에서 틱할 수 있는 남)의 컴포넌트를 읽으므로 틱 밖 게임 스레드에서 받는다. 예전에는 압력판이 있는 기믹마다 매 틱 큐에 일을 올렸다.
 *          이제 시스템이 프레임마다 일 하나를 `ApplyPrePhysics` 의 틱 뒤 큐에 넣고, 기믹마다 `applyPlateWeights` 를 등록 순서로 부른다. 기믹의 틱 그룹이 `PrePhysics` 라
 *          예전 일과 같은 큐 비우기에서 돌고, 다음 틱의 스텝이 읽는 사본인 것도 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickComponent.h"

namespace sw
{
    /** @class GimmickPlateSystem @brief 매니저 하나에 하나씩 붙는 압력판 무게 사본의 프레임 일입니다(`GimmickComponent::applyPlateWeights`). 파일 머리말 참고. */
    class SW_GAME_API GimmickPlateSystem final : public ComponentFrameSystem<GimmickPlateSystem, GimmickComponent, &GimmickComponent::applyPlateWeights>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "GimmickPlateSystem";
    };
} // namespace sw
