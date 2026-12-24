/**
 * @file LawPursuitComponent.h
 * @brief 수배 단계가 보내는 추적 세력입니다. 이 오브젝트 자리(초소 · 보안관 사무소)에 미리 둔 추적자를 단계 수만큼 내보내고 거둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorTypes.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class LawPursuitComponent
     * @brief `_listUnit` 의 추적자(꺼 둔 `StealthObserverComponent` 오브젝트)를 앞에서부터 보냅니다. 쓰러진 추적자는 세지 않아 다음 예비가 나갑니다.
     * @details 보낼 수는 `LawPursuitDef::_lawmen` 이고, 수배가 풀려 0 이 되면 모두 거둡니다. 게임이 틱 밖(게임 스레드)에서 부릅니다.
     *          미리 둔 예비를 켜는 방식이라 추적자 수 · 자리가 씬 데이터에 있고 결과가 결정적입니다.
     */
    REFLECT( Category = "Law", DisplayName = "Law Pursuit", Tooltip = "Sends and recalls the reserve pursuers of a wanted level from this post" )
    class SW_GAME_API LawPursuitComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LawPursuitComponent );

        explicit LawPursuitComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~LawPursuitComponent() override = default;

        /**
         * @brief 살아 있는 추적자 @p lawmanCount 명을 내보내고 나머지는 거둡니다.
         * @param bSeen 법이 지금 대상을 보면 true 입니다. 나가 있는 추적자에게 @p targetPosition 을 새로 알립니다(못 보면 마지막으로 들은 자리를 뒤진다).
         */
        void  update( GameObjectManager& manager, int32 lawmanCount, const float3& targetPosition, bool bSeen );
        int32 getSentCount() const { return _sentCount; }

    private:
        PROPERTY( Category = "Pursuit", DisplayName = "Units", Tooltip = "Names of the inactive pursuer objects, sent in this order" )
        vector<hashed_string> _listUnit{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _sentCount{ 0 };
    };
} // namespace sw
