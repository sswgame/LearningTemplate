/**
 * @file WesternProtagonistComponent.h
 * @brief 바꿔 가며 플레이하는 주인공 한 사람의 폰에 다는 이름표입니다(GTA V 의 캐릭터 전환).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class WesternProtagonistComponent
     * @brief 주인공의 id 입니다. 지갑 · 명예 · 수배 · 사업은 모두 함께 쓰고(`WesternOutlaw`), id 는 조종할 폰을 고르고 사업의 주인 제한(`<Business owner>`)을 판정합니다.
     */
    REFLECT( Category = "Western", DisplayName = "Western Protagonist", Tooltip = "Marks a pawn as one of the protagonists the player can switch between" )
    class SW_KIT_API WesternProtagonistComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WesternProtagonistComponent );

        explicit WesternProtagonistComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~WesternProtagonistComponent() override = default;

        const hashed_string& getID() const { return _id; }

        /** @brief 씬에서 id 가 @p id 인 주인공입니다. 없으면 nullptr 입니다. */
        static const WesternProtagonistComponent* find( const GameObjectManager& manager, const hashed_string& id );
        /** @brief @p currentID 다음 차례(오브젝트 id 순, 끝이면 처음)의 주인공입니다. 씬에 주인공이 없으면 nullptr 입니다. */
        static const WesternProtagonistComponent* findNext( const GameObjectManager& manager, const hashed_string& currentID );

    private:
        PROPERTY( Required, Category = "Protagonist", DisplayName = "Id", Tooltip = "Name of this protagonist; <Business owner> in the western catalog refers to it" )
        hashed_string _id{};
    };
} // namespace sw
