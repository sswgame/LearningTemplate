/**
 * @file CharacterBodyDynamicsInspection.h
 * @brief 몸 동작 컴포넌트의 상태를 도구가 볼 수 하나로 줄이는 계산입니다. 컴포넌트의 공개 읽기만 쓴다.
 * @details 감시 값(`CharacterBodyDynamicsDevEntries`)과 에디터의 신체 꾸미기 화면이 같은 수를 보인다. 게임은 부르지 않아 컴포넌트 멤버로 두지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class CharacterBodyDynamicsComponent;

    /** @struct CharacterBodyDynamicsInspection @brief 몸 동작 컴포넌트 하나에서 도구가 보일 수를 구합니다. */
    struct SW_DEV_GAME_API CharacterBodyDynamicsInspection
    {
        /** @brief 뼈마다 흔들림 끝 입자가 애니메이션 자리에서 벗어난 거리 가운데 가장 큰 값(미터)입니다. 리그가 준비되지 않았으면 0 입니다. */
        static float32 computeJiggleDisplacement( const CharacterBodyDynamicsComponent& dynamics );
        /** @brief 체액 채널 마스크 텍셀 가운데 가장 큰 값입니다. 표면 상태가 꺼졌거나 몸 프로필이 없으면 0 입니다. */
        static float32 computeFluidWetness( const CharacterBodyDynamicsComponent& dynamics );
        /** @brief 번짐 격자의 희석 가운데 가장 큰 값입니다. 번짐이 없으면 0 입니다. */
        static float32 computeMaxSmearDilution( const CharacterBodyDynamicsComponent& dynamics );
    };
} // namespace sw
