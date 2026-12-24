/**
 * @file EvolutionDef.h
 * @brief 진화의 공용 규칙입니다: 분기 하나(`EvolutionDef`)의 조건 판정과 모으기, 확인 · 취소를 기다리는 상태(`EvolutionPending`), 되돌리기 기록(`EvolutionRecord`).
 * @details 몬스터 · 펫 · 장비 · 스킬이 같은 조건 칸(아이템 · 레벨 · 친밀도 · 시간대 · 장소 · 교환 · 재료)을 씁니다. 형태를 바꾸는 일(종 · 아이템 · 어빌리티 id)만 각자 합니다.
 *          뱀파이어 서바이버식 무기 진화(`RunUpgradeKind::Evolution`)는 판 안의 뽑기 규칙(선행 · 교체)이라 따로 둔다.
 *          육성 형태(`RaisingFormDef`)는 날이 바뀌면 조건 글(`_when`)로 저절로 갈리고 확인 · 값 · 되돌리기가 없어 따로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;
    class Inventory;
    struct ItemDef;

    /** @brief 지금 대상의 상태와 일어난 계기(아이템 사용 · 교환 · 성장)입니다. */
    struct EvolutionContext
    {
        hashed_string _itemID{};    ///< 쓴 아이템. 비어 있으면 아이템 계기가 아니다
        hashed_string _timeOfDay{}; ///< 지금 시간대
        hashed_string _place{};     ///< 지금 장소
        int32         _level{ 0 };
        int32         _friendship{ 0 };
        bool          _bTrade{ false }; ///< 교환 직후
    };

    /**
     * @brief `<Evolve to="…" item="…" level="16" friendship="220" time="Night" place="glade" trade="true" material="…" materialCount="3" revertible="true"/>` 분기 하나입니다. 적은 조건이 모두 맞아야 합니다.
     * @details 계기는 서로 섞이지 않는다: `item` 이 있으면 그 아이템을 쓸 때만, `trade` 면 교환 직후에만, 둘 다 없으면 레벨업 같은 성장 때만 본다(포켓몬의 돌 · 교환 · 레벨 진화).
     *          `material` 은 계기가 아니라 확인할 때 가방에서 드는 값이다.
     */
    REFLECT()
    struct SW_GAME_API EvolutionDef
    {
        REFLECT_BODY();

        /** @brief 조건 칸의 비트입니다. 형태를 바꾸는 쪽이 줄 수 있는 조건만 데이터에 적게 로드가 거른다(`findUnsupportedCondition`). */
        static constexpr uint32 kItem       = 1u << 0;
        static constexpr uint32 kLevel      = 1u << 1;
        static constexpr uint32 kFriendship = 1u << 2;
        static constexpr uint32 kTime       = 1u << 3;
        static constexpr uint32 kPlace      = 1u << 4;
        static constexpr uint32 kTrade      = 1u << 5;
        static constexpr uint32 kMaterial   = 1u << 6;

        PROPERTY( Name = "to", Required )
        hashed_string _targetID{};
        PROPERTY( Name = "item" )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY( Min = 0 )
        int32 _level{ 0 }; ///< 0이면 레벨 조건이 없다
        PROPERTY( Min = 0 )
        int32 _friendship{ 0 }; ///< 0이면 친밀도 조건이 없다
        PROPERTY( Name = "time" )
        hashed_string _timeOfDay{}; ///< 비면 아무 때나
        PROPERTY( Name = "place" )
        hashed_string _place{}; ///< 비면 아무 데서나
        PROPERTY( Name = "trade" )
        bool _bTrade{ false };
        // shortcut: 재료는 분기마다 한 종류다, 두 종류 넘게 드는 데이터가 생기면 `ItemStackList` 로 올린다
        PROPERTY( Name = "material" )
        CatalogKey<ItemDef> _materialID{};
        PROPERTY( Name = "materialCount", Min = 1 )
        int32 _materialCount{ 1 };
        PROPERTY( Name = "revertible" )
        bool _bRevertible{ false };

        /** @brief 계기와 조건이 맞는지입니다. 재료는 보지 않는다(`hasMaterials`). */
        bool isMet( const EvolutionContext& context ) const
        {
            const bool bTriggerMatches = _itemID.key() == context._itemID && _bTrade == context._bTrade;
            const bool bGrown          = context._level >= _level && context._friendship >= _friendship;
            const bool bAtTime         = _timeOfDay.empty() || _timeOfDay == context._timeOfDay;
            const bool bAtPlace        = _place.empty() || _place == context._place;
            return bTriggerMatches && bGrown && bAtTime && bAtPlace;
        }

        /** @brief 드는 재료(와 가방에서 쓰는 계기 아이템)가 @p pBag 에 있으면 true 입니다. 재료가 없는 분기는 가방이 없어도 됩니다. */
        bool hasMaterials( const Inventory* pBag, bool bItemFromBag ) const;
        /** @brief 적은 조건 가운데 @p supportedMask 에 없는 것의 속성 이름입니다. 모두 있으면 nullptr 입니다. */
        const utf8* findUnsupportedCondition( uint32 supportedMask ) const;

        /**
         * @brief 지금 맞는 분기의 대상 id 를 적힌 순서로 모읍니다(같은 대상은 한 번).
         * @param pBag 계기 아이템 · 재료를 가진 가방입니다. 가방에서 아이템을 골라 쓰는 쪽(펫 · 장비 · 스킬)은 @p context 의 `_itemID` 를 비우고 부릅니다.
         */
        static void collectMet( const vector<EvolutionDef>& listEvolution, const EvolutionContext& context, const Inventory* pBag, vector<hashed_string>& outListTarget );
        /** @brief 대상이 @p targetID 이고 지금 맞는 첫 분기입니다(`collectMet` 과 같은 규칙). 없으면 nullptr 입니다. */
        static const EvolutionDef* findChoice( const vector<EvolutionDef>& listEvolution, const EvolutionContext& context, const hashed_string& targetID, const Inventory* pBag );
    };

    /**
     * @brief 개체 하나의 되돌리기 기록입니다. 확인한 진화를 `commit` 이 적고 `revert` 가 되짚습니다.
     * @details 여러 형태가 같은 대상으로 진화할 수 있어 카탈로그를 거꾸로 읽어서는 앞 형태를 정할 수 없다. 되돌릴 수 없는 분기를 지나면 그 앞으로는 돌아가지 못합니다.
     */
    REFLECT()
    struct SW_GAME_API EvolutionRecord
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        vector<hashed_string> _listPastForm{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _declinedLevel{ 0 }; ///< 이 레벨까지는 자동 진화를 다시 묻지 않는다(취소 · 되돌리기)

        /**
         * @brief @p chosen 분기의 재료를 @p pBag 에서 빼고 @p currentID 를 적습니다. 재료가 모자라면 아무것도 바꾸지 않고 false 입니다.
         * @param bItemFromBag 계기 아이템도 가방에서 빼면 true 입니다(아이템을 따로 세는 쪽은 false).
         */
        [[nodiscard]] bool commit( const EvolutionDef& chosen, const hashed_string& currentID, Inventory* pBag, bool bItemFromBag );
        /** @brief 앞 형태를 꺼냅니다. 되돌릴 것이 없으면 없음입니다. 재료는 돌려주지 않습니다. */
        optional<hashed_string> revert();
        bool                    canRevert() const { return _listPastForm.empty() == false; }
        /** @brief @p level 까지는 자동 진화를 다시 묻지 않습니다(취소 · 되돌리기 · 진화 직후). 성장이 없는 대상(0)도 막히게 1 로 적습니다. */
        void decline( int32 level ) { _declinedLevel = level > 1 ? level : 1; }
        bool isDeclined( int32 level ) const { return _declinedLevel > 0 && level <= _declinedLevel; }
    };

    /**
     * @brief 시작해서 확인 · 취소를 기다리는 진화입니다(포켓몬의 진화 연출과 B 취소). 확인할 때 조건을 다시 판정합니다(`EvolutionDef::findChoice`).
     * @details 분기가 하나면 연출 시간이 지난 뒤 `advance` 가 그 대상을 돌려주고, 여럿이면 고를 때까지 기다립니다.
     */
    REFLECT()
    struct SW_GAME_API EvolutionPending
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        vector<hashed_string> _listTarget{}; ///< 시작할 때 맞은 분기의 대상(화면이 보인다)
        PROPERTY( RuntimeState )
        hashed_string _itemID{}; ///< 계기 아이템
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _elapsed{ 0.0f };
        PROPERTY( RuntimeState )
        bool _bTrade{ false };

        bool isActive() const { return _listTarget.empty() == false; }
        /** @brief 맞는 분기가 있으면 기다리기 시작하고 true 입니다. */
        [[nodiscard]] bool start( const vector<EvolutionDef>& listEvolution, const EvolutionContext& context, const Inventory* pBag );
        /** @brief 시간을 @p deltaTime(초) 흘립니다. 분기가 하나이고 @p showTime 이 지나면 그 대상입니다. */
        optional<hashed_string> advance( float32 deltaTime, Duration showTime );
        void                    cancel() { *this = EvolutionPending{}; }
    };
} // namespace sw
