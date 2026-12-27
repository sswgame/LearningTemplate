/**
 * @file QuestCatalog.h
 * @brief 퀘스트 정의입니다. 선행 퀘스트와 레벨, 단계(목표, 다음 단계, 선택지 분기, 완료, 실패), 보상을 담습니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct ItemDef;

    /** @brief 보상의 `<Action>` 속성 스키마입니다. */
    REFLECT()
    struct QuestRewardActionRowDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _call{};
    };

    /** @brief 일지가 스스로 세는 목표 종류입니다(`QuestLogComponent`). 데이터 이름은 열거자 이름이고(`QuestObjective::getCountedTypeName`), 대상 꼴은 `isTagTargetType` 의 표가 정한다. */
    ENUM()
    enum class QuestTrackedObjectiveType : uint8
    {
        Defeat = 0, ///< 쓰러뜨린 대상의 태그로 센다(`tag` 를 적는다)
        Interact,   ///< 상호작용 이름으로 센다
        Cue,        ///< 연출 신호 이름으로 센다
        Count,
    };

    /**
     * @brief 목표 하나입니다. "무엇을(종류) 누구에게(대상) 몇 번" 하는지 담습니다. 종류는 게임이 정하는 이름입니다("Kill", "Collect", "Talk", "Reach").
     * @details 대상은 셋 중 하나만 적는다. 아이템 대상(`item`), 이름 대상(`target` — 상호작용 · 연출 신호 · 서식지 이름), 태그 대상(`tag` — 쓰러뜨린 대상이 단 태그)이다.
     *          태그 칸은 다른 태그 칸처럼 읽을 때 태그 등록 표와 대조된다.
     */
    REFLECT()
    struct SW_GAME_API QuestObjective
    {
        REFLECT_BODY();

        /** @brief 일지가 스스로 세는 종류의 데이터 이름(`<Objective type="…">`, 열거자 이름)입니다. 리플렉션 이름 표의 이름이라 부를 때마다 이름을 새로 만들지 않는다. */
        static hashed_string getCountedTypeName( QuestTrackedObjectiveType type );
        /** @brief 종류 @p type 의 목표가 태그 대상이면 true 입니다. `QuestTrackedObjectiveType` 에 없는 종류(게임이 정한 것)는 이름 대상이다. */
        static bool isTagTargetType( const hashed_string& type );

        PROPERTY( Required )
        hashed_string _type{};
        PROPERTY()
        hashed_string _target{}; ///< 이름 대상(아이템이 아닌 것 — 상호작용 · 연출 신호 · 서식지 …)
        PROPERTY( Name = "item" )
        CatalogKey<ItemDef> _item{}; ///< 아이템 대상(`Deliver` · `Collect` …). 칸 형식이 아이템 카탈로그를 알아 쿠커가 그 아이템의 에셋을 따라간다
        PROPERTY()
        TagID _tag{}; ///< 태그 대상(`isTagTargetType` 인 종류)
        PROPERTY()
        string _text{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
        PROPERTY()
        bool _bOptional{ false }; ///< 끝내지 않아도 단계가 넘어간다. 보너스 보상이나 다른 결말의 조건에 쓴다

        /** @brief 이름 대상 또는 아이템 대상의 id 입니다(둘 중 적은 쪽, 카탈로그 읽기가 하나만 적게 한다). */
        const hashed_string& getTargetName() const { return _item.empty() ? _target : _item.key(); }

        /** @brief 이름으로 알린 일(@p type, @p target)이 이 목표에 세이는가입니다. 태그 대상 목표는 이름으로 세지 않는다. */
        bool matches( const hashed_string& type, const hashed_string& target ) const { return _type == type && _tag.isValid() == false && getTargetName() == target; }
        /** @brief 태그로 알린 일(@p type, @p tag)이 이 목표에 세이는가입니다. */
        bool matchesTag( const hashed_string& type, TagID tag ) const { return _type == type && _tag.isValid() && _tag == tag; }
    };

    /** @brief 선택지 하나입니다. 고르면 그 단계로 넘어갑니다. */
    REFLECT()
    struct QuestBranch
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _choice{};
        PROPERTY( Required, Name = "next" )
        hashed_string _nextStage{};
    };

    /** @brief 보상입니다. 아이템은 값 목록(`ItemStackList`)이고, 그 밖의 보상(경험치, 돈, 평판)은 이름과 수치의 쌍입니다. */
    struct QuestReward
    {
        ItemStackList          _items{};
        StatBlock              _values{};     ///< `xp="100" gold="50" rep.town="10"` 형식이다. 이름의 뜻은 게임이 해석한다
        vector<GameActionCall> _listAction{}; ///< `<Action call="flag.set(wolvesDead)"/>` — 단계에 들어설 때 일지가 부른다(공통 조건 · 동작)

        bool isEmpty() const { return _items.isEmpty() && _values.isEmpty() && _listAction.empty(); }
    };

    /** @brief 단계 하나입니다. */
    REFLECT()
    struct QuestStep
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "next" )
        hashed_string _nextStage{}; ///< 목표를 다 하면 넘어갈 단계. 비어 있으면 완료나 실패 단계이거나 선택지 단계이다
        PROPERTY()
        string                 _text{}; ///< 일지에 표시할 텍스트
        vector<QuestObjective> _listObjective{};
        vector<QuestBranch>    _listBranch{}; ///< 있으면 목표를 다 한 뒤 선택을 기다린다
        QuestReward            _reward{};     ///< 이 단계에 들어설 때 준다. 완료 단계이면 퀘스트 보상이다
        PROPERTY( Name = "time", Min = 0, Units = s )
        Duration _timeLimit{}; ///< 넘으면 실패한다. 0 이면 제한이 없다
        PROPERTY()
        bool _bComplete{ false };
        PROPERTY()
        bool _bFail{ false };
        PROPERTY()
        bool _bCheckpoint{ false }; ///< 재도전 정책이 `Checkpoint` 면 실패 뒤 마지막으로 들어선 이 표시의 단계부터 다시 한다
    };

    /** @brief 실패한 퀘스트를 다시 받는 정책입니다. 실패에만 걸리고 포기(`abandon`)는 언제든 다시 받는다. */
    ENUM()
    enum class QuestRetryPolicy : uint8
    {
        Immediate = 0, ///< 바로 다시 받는다
        Delayed,       ///< `retryDelay` 가 지난 뒤
        Checkpoint,    ///< 바로 받되 마지막 `checkpoint` 단계부터
        Never,         ///< 다시 받지 못한다
    };

    /** @brief 퀘스트 하나입니다. 첫 단계에서 시작합니다. */
    REFLECT()
    struct SW_GAME_API QuestDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _name{}; ///< 적지 않으면 id
        PROPERTY( Name = "requires" )
        vector<hashed_string> _listRequiredQuest{}; ///< 끝낸(완료한) 퀘스트
        vector<QuestStep>     _listStage{};
        PROPERTY( Name = "requiresFailed" )
        vector<hashed_string> _listRequiredFailedQuest{}; ///< 실패한 적 있는 퀘스트 — 실패 분기 퀘스트가 적는다
        QuestReward           _failure{};                 ///< `<Failure>` — 실패하면 부르는 동작(세계 상태 · 평판 · NPC). 재도전해도 되돌리지 않는다
        PROPERTY( Name = "level" )
        int32 _requiredLevel{ 0 }; ///< 받을 수 있는 최소 레벨
        PROPERTY()
        bool _bRepeatable{ false };
        PROPERTY( Name = "retry" )
        QuestRetryPolicy _retryPolicy{ QuestRetryPolicy::Immediate };
        PROPERTY( Min = 0, Units = s )
        Duration _retryDelay{}; ///< `Delayed` 만 쓴다(0 보다 커야 한다)

        const QuestStep* findStage( const hashed_string& stageID ) const;
    };

    /**
     * @class QuestCatalog
     * @brief XML 형식입니다.
     * @code
     *     <QuestCatalog>
     *       <Quest id="wolves" name="Wolf Trouble" level="2" requires="intro" repeatable="false">
     *         <Stage id="hunt" next="report" text="Kill wolves" time="0">
     *           <Objective type="Kill" target="wolf" count="5" text="Wolves slain"/>
     *           <Objective type="Collect" item="pelt" count="3" optional="true"/>
     *         </Stage>
     *         <Stage id="report"><Objective type="Talk" target="elder"/><Branch choice="spare" next="mercy"/><Branch choice="kill" next="blood"/></Stage>
     *         <Stage id="mercy" complete="true"><Reward xp="100" rep.town="10"><Item item="ring" count="1"/><Action call="flag.set(spared)"/></Reward></Stage>
     *         <Stage id="blood" complete="true"><Reward xp="150"/></Stage>
     *       </Quest>
     *     </QuestCatalog>
     * @endcode
     *          실패: `<Quest retry="Immediate|Delayed|Checkpoint|Never" retryDelay="30" requiresFailed="…">` 와 `<Failure><Action call="…"/></Failure>`, 단계의 `checkpoint="true"`.
     */
    class SW_GAME_API QuestCatalog : public GameCatalog<QuestDef, XMLCatalog<QuestCatalog>>
    {
        friend class XMLCatalog<QuestCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "quests";
        /** @brief 이 에셋 종류의 접미사입니다. 매니페스트가 선언하지 않은 파일(편집 창이 여는 사본 · 모드 층)도 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".quests.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 데이터 종류입니다(등록은 `QuestCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 자리는 팩 매니페스트가 선언한다. */
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ kDataType, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPackDeclaration();

        /** @brief 퀘스트 정의가 없는 카탈로그입니다. 정의 없이 일지를 여는 판(허브)이 `QuestLog` 에 건넵니다. */
        [[nodiscard]] static const QuestCatalog& getEmpty();

    private:
        static constexpr const utf8* kXMLRootName = "QuestCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadQuest( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<QuestCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, QuestCatalog );
} // namespace sw
