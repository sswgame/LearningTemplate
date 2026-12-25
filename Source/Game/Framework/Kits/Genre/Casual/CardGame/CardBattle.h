/**
 * @file CardBattle.h
 * @brief 덱 빌딩 전투의 코어를 구현합니다. 문스톤 아일랜드나 슬레이 더 스파이어 류를 작게 줄인 것으로, 뽑을 더미, 손, 버린 더미, 소멸 더미를 두고 턴마다 에너지와 뽑기를 처리합니다.
 *        카드 효과(피해, 방어, 뽑기, 에너지)는 데이터로 적고, 적 하나가 의도를 차례대로 실행합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardPile.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class XMLNode;

    /** @brief 효과의 종류입니다. */
    ENUM()
    enum class CardBattleEffectKind : uint8
    {
        Damage = 0, ///< 상대의 방어를 먼저 깎고, 남은 만큼 체력을 깎는다
        Block,      ///< 내 방어를 올린다(내 다음 턴이 시작되면 사라진다)
        Draw,
        Energy
    };

    /** @brief 효과 하나입니다. 데이터는 `종류:양` 이다(`effects="Damage:6,Block:4"`). */
    REFLECT()
    struct CardBattleEffect
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CardBattleEffectKind _kind{ CardBattleEffectKind::Damage };
        PROPERTY( Required, Min = 0 )
        int32 _amount{ 0 }; ///< 음수 공격은 `endTurn` 의 빼기가 더하기로 뒤집혀 체력과 방어를 채운다 — 읽기는 `Min` 이 거절한다
    };

    /** @brief 카드 정의입니다. */
    REFLECT()
    struct CardBattleCardDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "effects" )
        vector<CardBattleEffect> _listEffect{};
        PROPERTY( Min = 0 )
        int32 _cost{ 1 };
        PROPERTY()
        bool _bExhaust{ false }; ///< 쓰면 소멸 더미로 간다(이번 전투에서 다시 나오지 않는다)
        PROPERTY( Min = 0 )
        int32 _tribute{ 0 }; ///< 낼 때 제물로 바치는 손의 다른 패 장수(Inscryption). 바친 패는 소멸 더미로 간다
    };

    /** @brief 덱의 한 장(덱 index)에 새긴 효과 하나입니다(각인 합치기). 카드를 낼 때 카드의 효과 뒤에 적용한다. */
    REFLECT()
    struct CardBattleImprint
    {
        REFLECT_BODY();

        PROPERTY( Min = 0 )
        int32 _deckIndex{ 0 };
        PROPERTY()
        CardBattleEffect _effect{};
    };

    /** @brief 덱 하나입니다(`<Deck id="starter" cards="strike,strike,defend"/>`). */
    REFLECT()
    struct CardBattleDeckDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "cards", Required )
        vector<hashed_string> _listCard{}; ///< 카드 정의 id(같은 카드는 장수만큼 적는다) — 카탈로그의 카드인지는 참조 표(`datacatalogreferences.xml`)가 본다
    };

    /** @brief 상대 하나입니다(`<Enemy id="slime" name="Slime" hp="30" intents="Damage:6,Block:4"/>`). */
    REFLECT()
    struct CardBattleEnemyDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY( Name = "intents" )
        vector<CardBattleEffect> _listIntent{}; ///< 턴마다 차례대로 하는 일(Damage · Block)
        PROPERTY( Name = "hp", Required, Min = 1 )
        int32 _hp{ 1 };
    };

    /** @brief `<Encounter kind="Battle" enemy="slime"/>` — 노드 종류에서 나오는 상대 하나입니다. */
    REFLECT()
    struct CardRunEncounterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _kind{};
        PROPERTY( Required )
        hashed_string _enemy{};
    };

    /**
     * @brief 갈림길 한 판(`<Run id="descent" deck="starter" maxHP="40" restHeal="12" floors="4" columns="1" paths="1" rewards="strike,bite">`)입니다.
     * @details 자식은 `RunMap` 의 `<Node>` · `<Floor>` 와 `<Encounter>` 이다. 쉼터(`restKind`)와 제단(`altarKind`) 종류는 상대가 없고, `<Node>` · `<Floor>` 의 그 밖의 종류는 `<Encounter>` 가 있어야 한다.
     */
    REFLECT()
    struct CardRunDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "deck", Required )
        hashed_string _deckID{};
        PROPERTY( Name = "maxHP", Required, Min = 1 )
        int32 _maxHP{ 1 };
        PROPERTY( Name = "restHeal", Min = 0 )
        int32 _restHeal{ 0 };
        PROPERTY( Name = "floors", Min = 2 )
        int32 _floorCount{ 2 };
        PROPERTY( Name = "columns", Min = 1 )
        int32 _columnCount{ 1 };
        PROPERTY( Name = "paths", Min = 1 )
        int32 _pathCount{ 1 };
        PROPERTY( Name = "rewards" )
        vector<hashed_string> _listReward{}; ///< 전투를 이기면 이 가운데 셋까지 보여 준다
        PROPERTY( Name = "secret" )
        hashed_string _secretCardID{}; ///< 방의 금고에 든 카드. 없으면 이 판에는 방이 없다
        PROPERTY( DefaultName )
        hashed_string _restKind{ "Rest" }; ///< 회복하거나 카드를 더는 노드 종류
        PROPERTY( DefaultName )
        hashed_string               _altarKind{ "Altar" }; ///< 카드를 새기는 노드 종류
        vector<RunNodeRule>         _listNodeRule{};
        vector<RunForcedFloorDef>   _listForcedFloor{};
        vector<CardRunEncounterDef> _listEncounter{};

        /** @brief 이 판의 지도 설정입니다(음수 층 번호는 끝에서 센다). */
        RunMapRules makeMapRules() const;
        /** @brief 노드 종류 @p kind 에서 싸우는지입니다(쉼터 · 제단이 아니다). */
        bool isBattleKind( const hashed_string& kind ) const { return kind != _restKind && kind != _altarKind; }
    };

    /**
     * @class CardBattleCatalog
     * @brief `<CardBattleCatalog><Card id="strike" name="Strike" cost="1" effects="Damage:6"/><Deck id="starter" cards="strike,strike"/>
     *        <Enemy id="slime" name="Slime" hp="30" intents="Damage:6"/></CardBattleCatalog>` 를 읽습니다.
     *        `effects` · `intents` 는 쉼표로 나눈 `종류:양`(Damage, Block, Draw, Energy — 상대의 할 일은 Damage · Block)입니다. 덱과 상대는 없어도 됩니다.
     */
    class SW_KIT_API CardBattleCatalog : public GameCatalog<CardBattleCardDef, XMLCatalog<CardBattleCatalog>>
    {
        friend class XMLCatalog<CardBattleCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `*.deckbattle.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "CardBattleCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<CardBattleCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".deckbattle.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `CardBattle.cpp` 의 줄이 로더를 더한다). 팩의 `*.deckbattle.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        CardBattleCatalog();

        const CardBattleDeckDef*  findDeck( const CatalogKey<CardBattleDeckDef>& key ) const { return _deckCatalog.find( key ); }
        const CardBattleEnemyDef* findEnemy( const CatalogKey<CardBattleEnemyDef>& key ) const { return _enemyCatalog.find( key ); }
        const CardRunDef*         findRun( const CatalogKey<CardRunDef>& key ) const { return _runCatalog.find( key ); }

    private:
        static constexpr const utf8* kXMLRootName = "CardBattleCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadCard( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadRun( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<CardBattleDeckDef>  _deckCatalog;
        GameCatalog<CardBattleEnemyDef> _enemyCatalog;
        GameCatalog<CardRunDef>         _runCatalog;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<CardBattleCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, CardBattleCatalog );

    /** @brief 전투 설정입니다. 값은 데이터(디렉터의 `_battleSettings`)에 있고 코드에는 기본값이 없다 — 디렉터가 그대로 넘긴다. */
    REFLECT()
    struct SW_KIT_API CardBattleRules
    {
        REFLECT_BODY();
        PROPERTY( Required, DisplayName = "Player HP", Min = 1 )
        int32 _playerHP{ 0 };
        PROPERTY( Required, DisplayName = "Energy", Tooltip = "Energy every turn", Min = 0 )
        int32 _energyPerTurn{ 0 };
        PROPERTY( Required, DisplayName = "Draw", Tooltip = "Cards drawn every turn", Min = 1 )
        int32 _drawPerTurn{ 0 };
        PROPERTY( Required, Min = 1 )
        int32 _handLimit{ 0 }; ///< 손이 넘치게 뽑은 패는 바로 버린 더미로 간다
    };

    /** @brief 적 하나입니다. 의도는 턴마다 차례대로 돌아갑니다. */
    REFLECT()
    struct CardBattleEnemy
    {
        REFLECT_BODY();

        PROPERTY()
        vector<CardBattleEffect> _listIntent{}; ///< Damage 는 공격, Block 은 방어이다(그 밖의 종류는 무시한다)
        PROPERTY( Min = 0 )
        int32 _hp{ 0 };
        PROPERTY( Min = 0 )
        int32 _block{ 0 };
        PROPERTY( Min = 0 )
        int32 _intentIndex{ 0 };

        /** @brief 이번 적 차례에 실행할 의도입니다. 의도가 없으면 nullptr 입니다. */
        const CardBattleEffect* findIntent() const
        {
            return _listIntent.empty() ? nullptr : &_listIntent[static_cast<size_t>( _intentIndex ) % _listIntent.size()];
        }
    };

    /**
     * @class CardBattle
     * @brief 한 전투를 진행합니다. 카드 한 장은 `Card` 이고 번호는 이 전투 안에서의 카드 index 입니다. 정의는 `findCardDef` 로 찾습니다. 시드를 쓰므로 결과가 결정적입니다.
     */
    REFLECT( Abstract )
    class SW_KIT_API CardBattle
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 덱(@p listDeckCardID 의 정의 id 목록)을 섞어 첫 턴을 연 전투를 만듭니다. 카탈로그에 없는 id 가 있으면 오류를 남기고 열지 않습니다(빼고 열면 오타 하나가 다른 덱이 된다).
         * @return 덱이 비거나 모르는 카드가 있으면 빈 값을 반환한다.
         * @details `Abstract`: 카탈로그를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다). 카탈로그 없는 전투가 형식으로 없어 메서드가 널을 검사하지 않는다(상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다).
         */
        [[nodiscard]] static optional<CardBattle> make( const CardBattleCatalog& catalog, const CardBattleRules& settings, const vector<hashed_string>& listDeckCardID,
                                                        const CardBattleEnemy& enemy, uint32 seed, const vector<CardBattleImprint>& listImprint = {} );
        /**
         * @brief 손의 @p handIndex 번째 패를 씁니다. 에너지가 모자라거나 내 턴이 아니면 false 를 반환합니다.
         * @param listTributeHandIndex 제물로 바칠 손의 다른 패입니다. 장수가 카드의 `tribute` 와 다르거나, 겹치거나, 낼 패 자신이면 false 입니다.
         */
        [[nodiscard]] bool playCard( int32 handIndex, const vector<int32>& listTributeHandIndex = {} );
        /** @brief 손의 @p handIndex 번째 패를 지금 낼 수 있는지(진행 중 · 손 안 · 에너지 · 바칠 패 충분)입니다. */
        bool canPlay( int32 handIndex ) const;
        /** @brief 카탈로그의 카드 @p cardID 한 장을 덱에 더해 손에 쥐여 줍니다(뽑을 더미의 순서는 그대로다). 진행 중이 아니거나 없는 카드이거나 손이 찼으면 false 입니다. */
        [[nodiscard]] bool addCardToHand( const hashed_string& cardID );
        /** @brief 턴을 마칩니다. 손을 버리고, 적이 의도를 실행하고, 살아 있으면 다음 턴을 시작합니다(방어 초기화, 에너지, 뽑기). */
        void endTurn();

        /**
         * @brief 덱의 정의 id(카드 번호 순), 더미 넷, 적, 난수, 체력, 방어, 에너지, 턴, 단계를 씁니다. 카탈로그와 설정은 만들 때 받으므로 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 카탈로그에 없는 정의 id, 음수이거나 최대를 넘는 값, 덱과 맞지 않는 더미(빠지거나 겹친 카드)이거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        const CardBattleCardDef* findCardDef( const Card& card ) const;
        const CardPile&          getDrawPile() const { return _drawPile; }
        const CardPile&          getHand() const { return _hand; }
        const CardPile&          getDiscardPile() const { return _discardPile; }
        const CardPile&          getExhaustPile() const { return _exhaustPile; }
        const CardBattleEnemy&   getEnemy() const { return _enemy; }
        int32                    getPlayerHP() const { return _playerHP; }
        int32                    getPlayerBlock() const { return _playerBlock; }
        int32                    getEnergy() const { return _energy; }
        int32                    getTurn() const { return _turn; }
        MatchResult              getPhase() const { return _phase; }

    private:
        CardBattle( const CardBattleCatalog& catalog, const CardBattleRules& settings, const CardBattleEnemy& enemy, uint32 seed );

        void startTurn();
        void drawCards( int32 count );
        void applyEffect( const CardBattleEffect& effect );

    private:
        /// 카드 번호에서 카탈로그 index 로 가는 매핑이다. 손 본문이 정의 id 로 싣고 읽을 때 지금 카탈로그의 index 로 다시 찾는다.
        PROPERTY( CustomState )
        vector<int32> _listDefIndex;
        PROPERTY( RuntimeState )
        CardBattleEnemy _enemy{};
        PROPERTY( Transient )
        CardBattleRules _settings; ///< 만들 때 받는 설정이라 싣지 않는다
        PROPERTY( Transient )
        vector<CardBattleImprint> _listImprint; ///< 만들 때 받는 각인이라 싣지 않는다
        const CardBattleCatalog*  _pCatalog;
        PROPERTY( RuntimeState, Min = 0 )
        int32 _playerHP{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _playerBlock{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _energy{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _turn{ 0 };
        PROPERTY( RuntimeState )
        MatchResult _phase{ MatchResult::Lose };
        PROPERTY( RuntimeState )
        CardPile _drawPile{};
        PROPERTY( RuntimeState )
        CardPile _hand{};
        PROPERTY( RuntimeState )
        CardPile _discardPile{};
        PROPERTY( RuntimeState )
        CardPile _exhaustPile{};
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
    };
} // namespace sw
