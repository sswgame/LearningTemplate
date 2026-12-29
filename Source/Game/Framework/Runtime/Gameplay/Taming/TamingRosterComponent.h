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
#include "Engine/World/Object/Component/IDestroyHandler.h"

#include "Game/Framework/Runtime/Gameplay/Taming/TameableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Taming/TamingCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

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

        /** @brief 이 주인의 길든 생물 @p creature 를 기록으로 바꾸고 오브젝트를 지웁니다. 남의 것 · 쓰러진 것 · 타는 중 · 자리 없음 · 상태를 정하는 월드가 아니면 false 입니다. */
        [[nodiscard]] bool store( GameObject& creature );
        /** @brief 개발 명령 — 이름의 생물을 `store` 합니다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.store", Tooltip = "Store the named tamed creature of this owner" )
        bool storeByName( const hashed_string& creatureName );
        /** @brief 기록 @p index 를 주인 곁에 다시 세웁니다. 없는 번호 · 상태를 정하는 월드가 아님 · 프리팹이 생물을 세우지 못하면 false 이고 기록은 남는다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.summon", Tooltip = "Summon the stored creature at the given index next to this owner" )
        bool summon( int32 index );

        /**
         * @brief 기록 @p index 를 @p targetID 종으로 진화시킵니다. 조건(충성도 · 레벨 · 아이템 · 재료)이 맞는 분기가 없거나 상태를 정하는 월드가 아니면 false 이고 아무것도 바뀌지 않습니다.
         * @details 아이템 · 재료는 주인의 가방에서 뺍니다. 바뀐 종의 외형 · 능력은 다음 소환의 프리팹이 정합니다.
         */
        [[nodiscard]] FUNCTION( DevCommand = "taming.evolve", Tooltip = "Evolve the stored creature at the given index into the target species" )
        bool evolve( int32 index, const hashed_string& targetID );
        /** @brief 기록 @p index 를 앞 종으로 되돌립니다. 되돌릴 것이 없으면 false 입니다. 되돌린 생물은 레벨이 더 오를 때까지 저절로 진화하지 않습니다. */
        [[nodiscard]] FUNCTION( DevCommand = "taming.devolve", Tooltip = "Revert the stored creature at the given index to its previous species" )
        bool devolve( int32 index );

        FUNCTION( Watch = "Taming.StoredCount", Tooltip = "Number of creatures stored on target" )
        int32 getStoredCount() const { return static_cast<int32>( _listRecord.size() ); }

    private:
        friend struct TamingRosterComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 이 월드가 상태를 정하는 쪽(혼자 하는 판 · 서버)이면 true 입니다. */
        bool hasAuthority() const;
        /** @brief 보관으로 지운 생물을 되감기가 되살릴 때 @p record 를 도로 빼는 일입니다. */
        [[nodiscard]] DestroyUndo makeStoreUndo( const TamedCreatureRecord& record ) const;
        /** @brief 보관으로 지운 생물을 되감기가 되살릴 때 그 기록을 뺍니다. 소환했거나 다른 종으로 진화시켰으면 false 입니다. */
        [[nodiscard]] bool takeBackStored( uint64 receipt, const hashed_string& speciesID );

    private:
        PROPERTY( Category = "Taming", DisplayName = "Catalog", Tooltip = "Taming rules (*.taming.xml)" )
        AssetRef<TamingCatalog> _catalogPath{};
        PROPERTY( Category = "Taming", DisplayName = "Capacity", Min = 1 )
        int32 _capacity{ 6 };
        PROPERTY( RuntimeState )
        vector<TamedCreatureRecord> _listRecord{};
    };
} // namespace sw
