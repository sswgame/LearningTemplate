/**
 * @file TamingRosterComponent.h
 * @brief 길든 생물의 보관함입니다. 주인 오브젝트에 붙어 보관(기록하고 지운다)과 소환(프리팹을 세우고 기록을 입힌다)을 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /** @brief 보관한 생물 하나입니다. 오브젝트 핸들이 아니라 값이라 세이브에 그대로 실린다. */
    REFLECT()
    struct SW_GAME_API TamedCreatureRecord
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _speciesID{};
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _healthRatio{ 1.0f };
        PROPERTY( Min = 0 )
        int32 _affinity{ 0 };
        PROPERTY( Min = 0 )
        int32 _loyalty{ 0 };
        PROPERTY()
        PartyOrder _order{ PartyOrder::Attack };
    };
} // namespace sw

namespace sw
{
    /**
     * @class TamingRosterComponent
     * @brief 보관 · 소환은 상태를 정하는 월드가 하고 게임 스레드, 틱 밖에서만 부른다(`TamerComponent` · 개발 명령).
     */
    REFLECT( Category = "Gameplay", DisplayName = "Taming Roster", Tooltip = "Stores this object's tamed creatures as records and summons them again" )
    class SW_GAME_API TamingRosterComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit TamingRosterComponent( GameObject& owner );
        ~TamingRosterComponent() override = default;

        /** @brief 이 주인의 길든 생물 @p creature 를 기록으로 바꾸고 오브젝트를 지웁니다. 남의 것 · 쓰러진 것 · 자리 없음 · 상태를 정하는 월드가 아니면 false 입니다. */
        [[nodiscard]] bool store( GameObject& creature );
        /** @brief 개발 명령 — 이름의 생물을 `store` 합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.store", Tooltip = "Store the named tamed creature of this owner" ) bool storeByName( const hashed_string& creatureName );
        /** @brief 기록 @p index 를 주인 곁에 다시 세웁니다. 없는 번호 · 상태를 정하는 월드가 아님 · 프리팹이 생물을 세우지 못하면 false 이고 기록은 남는다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.summon", Tooltip = "Summon the stored creature at the given index next to this owner" ) bool summon( int32 index );

        FUNCTION( Watch = "Taming.StoredCount", Tooltip = "Number of creatures stored on target" )
        int32 getStoredCount() const { return static_cast<int32>( _listRecord.size() ); }

    private:
        PROPERTY( Category = "Taming", DisplayName = "Catalog", Tooltip = "Taming rules (*.taming.xml)" )
        AssetRef<TamingCatalog> _catalogPath{};
        PROPERTY( Category = "Taming", DisplayName = "Capacity", Min = 1 )
        int32 _capacity{ 6 };
        PROPERTY( RuntimeState )
        vector<TamedCreatureRecord> _listRecord{};
    };
} // namespace sw
