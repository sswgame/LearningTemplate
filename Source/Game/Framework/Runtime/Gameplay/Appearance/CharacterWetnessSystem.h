/**
 * @file CharacterWetnessSystem.h
 * @brief 표면 노출(`CharacterWetnessComponent` — 비 · 물이 몸 표면을 바꾼다)의 프레임 일을 한 곳에서 한 번에 하는 프레임 시스템입니다(`ComponentFrameSystem`).
 * @details 컴포넌트는 틱에서 게임 초만 쌓고(물 찾기 · 지붕 광선 · 외형 표면 쓰기는 게임 스레드 일이다), 이 시스템이 프레임마다 틱 뒤 큐에 일 하나를 넣어
 *          `ApplyPrePhysics` 의 틱 뒤 큐(노출의 틱 그룹 `DuringPhysics` 가 미루던 자리)에서 등록 순서로 돈다. 노출이 쓰는 외형 표면 상태는 외형의 다음 틱이 감쇠 · 머티리얼로 올린다.
 *          왜 씬 서브시스템이 아닌가: 씬 서브시스템 표(`SW_SCENE_SUBSYSTEM`)는 Engine 이미지 안에서만 채운다. GameFramework 의 타입은 프레임 시스템으로 붙고 뗀다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/GameObject/Tick/ComponentFrameSystem.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterWetnessComponent.h"

namespace sw
{
    /** @class CharacterWetnessSystem @brief 매니저 하나에 하나씩 붙는 표면 노출의 프레임 일입니다(`CharacterWetnessComponent::applyExposure`). 파일 머리말 참고. */
    class SW_GAME_API CharacterWetnessSystem final : public ComponentFrameSystem<CharacterWetnessSystem, CharacterWetnessComponent, &CharacterWetnessComponent::applyExposure>
    {
    public:
        /** @brief 매니저의 프레임 시스템 키입니다. */
        static constexpr const utf8* kFrameSystemKey = "CharacterWetnessSystem";
    };
} // namespace sw
