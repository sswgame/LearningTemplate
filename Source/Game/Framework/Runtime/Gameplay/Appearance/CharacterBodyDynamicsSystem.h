/**
 * @file CharacterBodyDynamicsSystem.h
 * @brief 캐릭터 몸 동작(`CharacterBodyDynamicsComponent` — 굽 · 지글 · 동공 · 체액)의 프레임 일을 한 곳에서 한 번에 하는 프레임 시스템입니다(`ComponentFrameSystem`).
 * @details 몸 동작은 예전에 컴포넌트마다 매 틱 일을 틱 뒤 큐로 미뤘다(눈 밝기 광선 · 표면 쓰기 · 남의 컴포넌트 쓰기는 게임 스레드 일이다). 컴포넌트는 틱에서 게임 초만 쌓고,
 *          이 시스템이 `ApplyPrePhysics` 의 틱 뒤 큐(몸 동작의 틱 그룹 `DuringPhysics` 가 미루던 자리)에서 등록 순서로 한 번에 돈다. 같은 프레임의 순서는 외형(`CharacterAppearanceComponent`)의
 *          틱 뒤 일보다 앞이다(예전에는 한 오브젝트 안의 틱 순서) — 몸 동작이 쓰는 표면 상태는 외형의 다음 틱이 머티리얼로 올리므로 결과는 같다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterBodyDynamicsComponent.h"

namespace sw
{
    /** @class CharacterBodyDynamicsSystem @brief 매니저 하나에 하나씩 붙는 몸 동작의 프레임 일입니다(`CharacterBodyDynamicsComponent::update`). 파일 머리말 참고. */
    class SW_GAME_API CharacterBodyDynamicsSystem final : public ComponentFrameSystem<CharacterBodyDynamicsSystem, CharacterBodyDynamicsComponent, &CharacterBodyDynamicsComponent::update>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "CharacterBodyDynamicsSystem";
    };
} // namespace sw
