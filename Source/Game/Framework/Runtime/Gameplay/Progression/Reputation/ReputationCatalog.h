/**
 * @file ReputationCatalog.h
 * @brief 평판과 호감도입니다. 세력(또는 NPC)마다 값, 범위, 단계를 가지며, 연결된 세력(돕는 쪽의 적은 미워함)이 있고, 하루마다 기준값으로 돌아갑니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/BondRules.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <initializer_list>

namespace sw
{
    class Archive;
    class Inventory;
    class ScheduleSimulation;
    class ValidationContext;
    class XMLNode;

    /** @brief 다른 세력으로 번지는 비율입니다. */
    REFLECT()
    struct SW_GAME_API ReputationLink
    {
        REFLECT_BODY();

        PROPERTY( Name = "faction", Required, InheritKey )
        hashed_string _factionID{};
        PROPERTY( Required )
        float32 _ratio{ 0.0f }; ///< 이 세력의 변화에 ratio 를 곱한 값이 그 세력에 적용된다. 적대 관계이면 음수이다. 빠진 비율을 0 으로 두지 않는다
    };

    /** @brief 세력이나 NPC 하나입니다. 범위 · 단계 · 활동 · 취향 · 감소는 `BondRules` 의 것입니다. */
    REFLECT()
    struct SW_GAME_API FactionDef : public BondRules
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 적지 않으면 id
        PROPERTY( XMLForm = Repeated, Name = "Link" )
        vector<ReputationLink> _listLink{};
    };

    /**
     * @class ReputationCatalog
     * @brief `<ReputationCatalog><Faction id="town" min="-1000" max="1000" start="0" decay="0" dailyCap="0" idleOnly="false">
     *        <Tier name="Hated" min="-1000"/><Tier name="Neutral" min="-100"/><Activity id="gift" points="10" perDay="1" perWeek="2"/>
     *        <Taste item="herb_wild" points="30"/><Taste tag="Produce" minQuality="1" points="15"/><Link faction="bandits" ratio="-0.5"/></Faction></ReputationCatalog>` 를 읽습니다.
     */
    class SW_GAME_API ReputationCatalog : public GameCatalog<FactionDef, XMLCatalog<ReputationCatalog>>
    {
        friend class XMLCatalog<ReputationCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "friendship";
        /** @brief 이 데이터 종류입니다(등록은 `ReputationCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<ReputationCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        /** @brief 세력이 하나도 없는 카탈로그입니다. 세력 정의 없이 값만 세는 곳(카탈로그 없이 여는 허브 장면, 단계를 적지 않은 식당)이 평판 상태를 열 때 빌립니다. 모르는 세력은 범위 0..1000 에 단계가 없다. */
        [[nodiscard]] static const ReputationCatalog& getEmpty();

    private:
        static constexpr const utf8* kXMLRootName = "ReputationCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadFaction( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ReputationCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, ReputationCatalog );

    /** @brief 단계가 바뀐 변화입니다. */
    struct ReputationEvent
    {
        hashed_string _factionID{};
        hashed_string _oldTier{};
        hashed_string _newTier{};
        int32         _value{ 0 };
    };

    /**
     * @struct ReputationEntry
     * @brief `ReputationState` 의 세력 하나의 값입니다. 리플렉션 구조체 — 상태 칸(`vector`)이 원소로 싣는다.
     */
    REFLECT()
    struct ReputationEntry
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _factionID{};
        PROPERTY()
        BondValue _bond{};
    };

    /**
     * @class ReputationState
     * @brief 한 플레이어의 세력별 값입니다. 카탈로그에 없는 id 도 받으며, 이때 범위는 0..1000 이고 단계는 없습니다. 이름 없는 NPC 의 호감도에 씁니다.
     */
    REFLECT( Abstract, ReadValidate = validateRead )
    class SW_GAME_API ReputationState
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "REPU" };

        /** @brief 카탈로그를 빌려 모두 시작값으로 엽니다. 카탈로그는 이 상태보다 오래 살아야 한다. 단계가 없는 판은 `ReputationCatalog::getEmpty()` 를 준다. */
        explicit ReputationState( const ReputationCatalog& catalog );
        /** @brief 값을 바꾸고 연결된 세력에도 번지게 합니다. 번짐은 한 단계만 일어나므로 서로 연결되어 있어도 반복되지 않습니다. 실제로 바뀐 값을 반환합니다. */
        int32 changeValue( const hashed_string& factionID, int32 delta );
        void  setValue( const hashed_string& factionID, int32 value );
        /** @brief 세력의 활동(`<Activity>`)을 @p day 에 할 수 있는지 봅니다. 세력이나 활동이 없으면 `UnknownActivity` 입니다. */
        BondResult canPerform( const hashed_string& factionID, const hashed_string& activityID, int32 day ) const;
        /**
         * @brief 활동 한 번을 하고 점수를 `changeValue` 로 더합니다(연결 세력에도 번진다).
         * @param pGift 선물이면 그 아이템(취향 점수), 아니면 nullptr
         * @param giftQuality 건넨 묶음의 품질(`InventorySlot::_quality` — 가방에서 꺼낸 조각의 것). 적지 않으면 아이템 정의의 품질만 봅니다
         */
        BondResult perform( const hashed_string& factionID, const hashed_string& activityID, int32 day, const ItemDef* pGift = nullptr, int32 giftQuality = 0 );
        /**
         * @brief 코드가 정한 활동(`BondRules::kTalkActivity` 들)을 합니다. 카탈로그에 세력이 있는데 이 세력이나 활동이 없으면 데이터 오류로 알립니다.
         * @details 데이터가 고른 활동(대화 동작 · 육성)은 `perform` 이 결과로 알린다. 카탈로그 없이 연 평판은 활동을 세지 않으므로 알리지 않는다.
         */
        BondResult performRequired( const hashed_string& factionID, const hashed_string& activityID, int32 day, const ItemDef* pGift = nullptr, int32 giftQuality = 0 );
        /**
         * @brief 가방 @p bag 의 @p itemID 가운데 @p factionID 에게 활동 @p activityID 의 선물로 건넬 칸입니다(`Inventory::findBestSlot`). 가방에 없으면 비어 있습니다.
         * @details 묶음의 품질마다 그 선물이 @p day 에 올릴 점수(`BondRules::consume` 을 사본에 돌린 값 — 취향 · 생일 · 첫 선물 · 하루 상한까지)를 재어 가장 높은 묶음을 고르고, 점수가 같으면 품질이 가장 낮은 묶음이다.
         *          스타듀 밸리는 손에 든 묶음을 플레이어가 고르지만 여기는 아이템 id 로 건네므로 칸을 규칙이 정한다 — 플레이어가 골랐을 묶음(점수를 가장 많이 받는 것 가운데 가장 싼 것)이 기본값이다.
         *          세력이 없으면 점수가 모두 같아 품질이 가장 낮은 묶음이다. 건넬 수 있는지는 보지 않는다(`canPerform` · `perform` 이 본다).
         */
        optional<int32> findGiftSlot( const hashed_string& factionID, const hashed_string& activityID, int32 day, const Inventory& bag, const hashed_string& itemID ) const;
        /** @brief 코드가 @p factionID 에게 할 활동이 데이터에 모두 있으면 true 입니다. 하나라도 없으면 오류를 남기고 false 입니다 — 판을 시작할 때 묻는다(카탈로그 없이 연 평판은 활동이 없으므로 false). */
        [[nodiscard]] bool hasRequiredActivities( const hashed_string& factionID, std::initializer_list<const utf8*> listActivityID ) const;
        /** @brief 하루가 지났을 때 부릅니다. 식는 세력을 시작값 쪽으로 되돌립니다. `idleOnly` 세력은 그날 활동이 없었을 때만 식습니다. */
        void advanceDay();

        int32         getValue( const hashed_string& factionID ) const;
        hashed_string getTierName( const hashed_string& factionID ) const;
        /**
         * @brief 단계 번호입니다. 0 이 가장 낮은 단계이고, 단계가 없으면 없음입니다.
         * @details 값이 가장 낮은 단계의 `min` 보다 작아도 0 이다. 단계에는 하한이 없어서 가장 낮은 단계로 떨어지며, "단계 밖" 은 없다.
         */
        optional<int32> getTierIndex( const hashed_string& factionID ) const;
        void            pollEvents( vector<ReputationEvent>& outListEvent );
        /** @brief id 가 NPC id 와 같은 세력의 단계 번호를 그 NPC 의 일정 호감도(`minAffinity`)에 넣습니다. 세력이 없는 NPC 의 호감도는 그대로 둡니다. */
        void writeScheduleAffinity( ScheduleSimulation& schedule ) const;
        /**
         * @brief 세력마다 id 와 값을 처음 만난 순서로 씁니다(리플렉션 상태 칸).
         *        `writeState` 가 쓴 바이트로 모두 복원합니다. 알림은 없습니다. 세력 id 가 비어 있으면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다. id 가 빈 세력을 거절한다(이름 칸은 범위로 적을 수 없다). 평판을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;
        /** @brief 상태를 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)가 부릅니다. 읽기 전 알림을 버린다. */
        void discardEvents() { _eventBuffer.clear(); }

    private:
        using Entry = ReputationEntry;

        Entry&            getOrCreateEntry( const hashed_string& factionID );
        const FactionDef* findFaction( const hashed_string& factionID ) const;
        /** @brief @p tierIndex 단계의 이름입니다. 단계가 없으면 빈 이름입니다. */
        static hashed_string getTierNameAt( const FactionDef* pFaction, const optional<int32> tierIndex );
        /** @brief 값에 @p delta 를 더해 범위로 자르고 실제로 바뀐 양을 돌려줍니다. 64 비트로 셈해 int32 끝값의 변화도 넘치지 않는다. */
        int64 applyDelta( const hashed_string& factionID, int64 delta );
        /** @brief `getTierIndex` 의 계산입니다. 값 이하인 마지막 단계를 고르고, 그런 단계가 없으면 0(가장 낮은 단계)이며, 단계가 아예 없으면 없음입니다. */
        static optional<int32> computeTierIndex( const FactionDef* pFaction, int32 value );

    private:
        PROPERTY( RuntimeState )
        vector<Entry> _listEntry{};
        PROPERTY( NoSave )
        NotificationBuffer<ReputationEvent> _eventBuffer;
        const ReputationCatalog*            _pCatalog; ///< 빌린 카탈로그(늘 있다 — 생성자가 받는다)
    };
} // namespace sw
