/**
 * @file PassiveLoadout.h
 * @brief 장비의 패시브를 몇 전투 동안 달고 싸우면 영구히 배우고, 비용 상한 안에서 골라 끼웁니다(33 원정대 픽토스 · 루미나, 옥토패스 서포트 어빌리티).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LiveProgress.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 패시브 하나입니다. */
    REFLECT()
    struct SW_GAME_API PassiveDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _cost{ 1 };
        PROPERTY( Min = 1 )
        int32 _battlesToLearn{ 4 };
    };
} // namespace sw

namespace sw
{
    /** @brief `PassiveLoadout` 의 데이터입니다. */
    REFLECT()
    struct SW_GAME_API PassiveRules
    {
        REFLECT_BODY();

        PROPERTY()
        vector<PassiveDef> _listPassive{};
        PROPERTY( Min = 0 )
        int32 _budget{ 10 };

        const PassiveDef* findPassive( const hashed_string& id ) const;
    };
} // namespace sw

namespace sw
{
    /** @brief 캐릭터 하나의 패시브 숙련과 끼운 목록입니다. */
    REFLECT()
    class SW_GAME_API PassiveLoadout
    {
    public:
        REFLECT_BODY();

        /** @brief 전투를 마쳤습니다. 장비가 주는 @p listWorn 의 숙련이 하나씩 오릅니다. */
        void finishBattle( const PassiveRules& rules, const vector<hashed_string>& listWorn );
        bool isLearned( const PassiveRules& rules, const hashed_string& passiveID ) const;
        /** @brief 배운 패시브를 비용 상한 안에서 끼웁니다. */
        [[nodiscard]] bool equip( const PassiveRules& rules, const hashed_string& passiveID );
        void               unequip( const hashed_string& passiveID );
        bool               isEquipped( const hashed_string& passiveID ) const;
        int32              computeUsedCost( const PassiveRules& rules ) const;

    private:
        PROPERTY( RuntimeState )
        vector<NamedCount> _listBattle{};
        PROPERTY( RuntimeState )
        vector<hashed_string> _listEquipped{};
    };
} // namespace sw
