/**
 * @file LawWitnessComponent.h
 * @brief 범죄를 볼 수 있는 사람의 컴포넌트입니다. 게임은 범죄 때마다 `collect` 로 후보를 모아 `LawState::commitCrime` 에 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class LawWitnessComponent
     * @brief 범죄를 볼 수 있는 사람입니다. 눈은 오브젝트 자리와 앞(+Z)입니다. 보안관이면 보는 즉시 신고되고, 보는 동안 수배가 식지 않습니다.
     */
    REFLECT( Category = "Law", DisplayName = "Law Witness", Tooltip = "A person who can see crimes; a lawman reports at once and keeps the wanted level from cooling" )
    class SW_GAME_API LawWitnessComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LawWitnessComponent );

        explicit LawWitnessComponent( GameObject& owner )
            : Component{ owner }
            , _bLawman{ SW_FALSE }
        {
        }
        ~LawWitnessComponent() override = default;

        /** @brief 씬의 목격자 후보를 오브젝트 id 순서로 모읍니다(방문 순서를 결과에 내지 않는다). 쓰러진 사람(`State.Dead`)은 뺍니다. */
        static void collect( const GameObjectManager& manager, vector<LawWitness>& outListWitness );

    private:
        PROPERTY( Category = "Witness", DisplayName = "Lawman", Tooltip = "Reports what he sees at once and keeps the wanted level from cooling while he sees the player" )
        uint8 _bLawman : 1;
    };
} // namespace sw
