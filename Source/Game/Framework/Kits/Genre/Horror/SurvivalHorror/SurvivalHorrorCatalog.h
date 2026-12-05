/**
 * @file SurvivalHorrorCatalog.h
 * @brief 생존 공포의 데이터를 담습니다. 아이템(격자 크기, 겹침, 회복, 정신력, 배터리), 조합, 괴물, 자물쇠(열쇠 · 다이얼, 기반 `LockDef`), 순서 퍼즐, 문서, 추리, 규칙 수치를 정의합니다.
 * @details 조합은 기반 `RecipeCatalog` 의 레시피(작업대 `Combine`, 재료 둘에서 결과 하나)로 담아 둔다. 약초 섞기도 제작과 같은 정의이다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/LockDef.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/GridInventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/RecipeCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ItemCatalog;
    class XMLNode;
    struct ItemDef;

    /** @brief 아이템의 쓰임입니다. */
    ENUM()
    enum class SurvivalHorrorItemKind : uint8
    {
        None = 0,
        Weapon,
        Ammo,
        Heal,     ///< 체력과 정신력을 회복한다(약초, 진정제)
        Key,      ///< 자물쇠를 연다
        SaveItem, ///< 잉크 리본이다. 세이브 한 번에 하나를 쓴다
        Battery,  ///< 손전등 배터리
        Document
    };

    /** @brief 세이브 제한 방식입니다. */
    ENUM()
    enum class SurvivalHorrorSaveMode : uint8
    {
        Unlimited = 0,
        Limited,  ///< 정해진 횟수만 세이브할 수 있다
        InkRibbon ///< 세이브마다 `SaveItem` 하나를 쓴다
    };

    /**
     * @brief 생존 공포의 아이템 조각입니다(`<Item id="herbGreen"><SurvivalHorrorItem kind="Heal" heal="25"/></Item>`, 공통 `ItemCatalog`).
     * @details 이름 · 겹침 수는 `ItemDef` 칸이고, 격자 칸 수는 `GridShape` 조각이다(없으면 1x1). 조각이 없는 아이템은 쓰임이 없다(`None`).
     */
    REFLECT()
    struct SurvivalHorrorItemFragment
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "SurvivalHorrorItem";

        PROPERTY( Name = "heal", Min = 0.0 )
        float32 _healAmount{ 0.0f }; ///< 쓰면 차는 체력
        PROPERTY( Name = "sanity", Min = 0.0 )
        float32 _sanityAmount{ 0.0f }; ///< 쓰면 차는 정신력
        PROPERTY( Name = "battery", Min = 0.0 )
        float32 _batteryAmount{ 0.0f }; ///< 쓰면 차는 손전등 배터리
        PROPERTY()
        SurvivalHorrorItemKind _kind{ SurvivalHorrorItemKind::None };
    };
} // namespace sw

namespace sw
{
    /** @brief 괴물 하나입니다. 목격 공포와 턴제 초자연 전투의 수치를 가집니다. */
    REFLECT()
    struct SurvivalHorrorMonsterDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0 )
        float32 _sanityLoss{ 10.0f }; ///< 처음 목격할 때 깎이는 정신력
        PROPERTY( Min = 0.01 )
        float32 _speed{ 1.0f }; ///< 턴제 전투의 속도
        PROPERTY( Min = 1 )
        int32 _toughness{ 3 }; ///< 턴제 전투에서 이만큼 성공을 쌓으면 쓰러진다
        PROPERTY( Min = 0 )
        int32 _damage{ 1 }; ///< 턴제 전투에서 한 번 때릴 때의 체력 피해
        PROPERTY( Min = 0 )
        int32 _horror{ 1 }; ///< 턴제 전투에서 공포 판정에 지면 깎이는 정신력
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 순서 퍼즐(종, 피아노, 석상 돌리기)입니다. 틀리면 처음부터 다시 합니다.
     * @details 걸음은 기믹 회로(`<Gimmick>`)가 적는다. 누르는 버튼은 트리거 노드(`Interaction`, 노드 id 가 걸음 이름)이고, 결과는 회로의 `Sequence` 노드 하나가 낸다(Done · OnStep).
     *          풀린 플래그는 `Flag` 노드가 쓴다(던전 장치와 같은 규칙 — `GimmickFlagBinding`).
     */
    REFLECT()
    struct SurvivalHorrorSequenceDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0.0 )
        float32 _mistakeSanity{ 0.0f }; ///< 틀릴 때 깎이는 정신력
        /// @brief 걸음 회로입니다. 읽을 때 기본 레지스트리로 검증했고 `Sequence` 노드가 꼭 하나 있다
        GimmickDef _circuit{};
    };
} // namespace sw

namespace sw
{
    /** @brief 문서(일지, 쪽지)입니다. 읽으면 단서가 생깁니다. */
    REFLECT()
    struct SurvivalHorrorDocumentDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        string _title{};
        PROPERTY( Name = "clues" )
        vector<hashed_string> _listClue{};
    };
} // namespace sw

namespace sw
{
    /** @brief 단서 보드의 연결 하나입니다. 순서는 상관없습니다(`isSame`). */
    REFLECT()
    struct SurvivalHorrorClueLink
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _first{};
        PROPERTY()
        hashed_string _second{};

        bool isSame( const hashed_string& first, const hashed_string& second ) const
        {
            return ( _first == first && _second == second ) || ( _first == second && _second == first );
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 추리 하나입니다. 정답과, 그 답에 이르는 데 꼭 필요한 단서 연결을 가집니다. */
    REFLECT()
    struct SurvivalHorrorDeductionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _answer{};
        PROPERTY()
        FlagName                       _flag{}; ///< 맞히면 1 이 되는 플래그(비면 없다)
        vector<SurvivalHorrorClueLink> _listRequiredLink{};
        PROPERTY( Min = 0.0 )
        float32 _wrongSanity{ 10.0f }; ///< 틀린 추리의 벌칙(정신력)
    };
} // namespace sw

namespace sw
{
    /** @brief 규칙 수치입니다. 시간 단위는 초입니다. */
    REFLECT()
    struct SurvivalHorrorRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Min = 1.0 )
        float32 _maxSanity{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _darknessDrain{ 2.0f }; ///< 빛 없이 어둠에 있으면 초당 깎이는 정신력
        PROPERTY( Min = 0.0 )
        float32 _sanityRegen{ 1.0f }; ///< 밝은 곳에서 초당 차는 정신력
        PROPERTY( Min = 0.0 )
        Duration _sanityRegenDelaySeconds{ Duration::fromSeconds( 3 ) }; ///< 마지막으로 깎인 뒤 이만큼 지나야 차기 시작한다
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _repeatSightingScale{ 0.25f }; ///< 이미 본 괴물을 다시 볼 때의 배율
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _hallucinationThreshold{ 0.3f }; ///< 정신력 비율이 이 값 아래면 환각이 생긴다
        PROPERTY( Min = 0.0 )
        float32 _maxAimSway{ 2.0f }; ///< 정신력이 0 일 때 조준 흔들림 배율에 더하는 양이다(1 + 이 값)
        PROPERTY( Min = 1.0 )
        float32 _maxBattery{ 100.0f };
        PROPERTY( Min = 0.0 )
        float32 _batteryDrain{ 1.0f }; ///< 손전등을 켜면 초당 쓰는 배터리
        PROPERTY( Min = 1, Max = 32 )
        int32 _gridWidth{ 6 };
        PROPERTY( Min = 1, Max = 32 )
        int32 _gridHeight{ 4 };
        PROPERTY( Min = 0 )
        int32 _maxSaves{ 0 }; ///< `Limited` 일 때의 횟수
        PROPERTY()
        SurvivalHorrorSaveMode _saveMode{ SurvivalHorrorSaveMode::Unlimited };
        PROPERTY()
        bool _bClearLinksOnWrong{ true }; ///< 틀린 추리 뒤 단서 연결을 모두 지운다
    };
} // namespace sw

namespace sw
{
    /** @brief `<Combine id="mixGR" a="herbGreen" b="herbRed" out="herbMix" count="1"/>` 의 스키마입니다(읽은 뒤 기반 `RecipeDef` 로 옮긴다). */
    REFLECT()
    struct SurvivalHorrorCombineDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Name = "a", Required )
        CatalogKey<ItemDef> _firstItem{};
        PROPERTY( Name = "b", Required )
        CatalogKey<ItemDef> _secondItem{};
        PROPERTY( Name = "out", Required )
        CatalogKey<ItemDef> _outItem{};
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
    };
} // namespace sw

namespace sw
{
    /**
     * @class SurvivalHorrorCatalog
     * @brief `<SurvivalHorrorCatalog><Rules saveMode="InkRibbon" gridWidth="6" .../>
     *        <Combine id="mixGG" a="herbGreen" b="herbGreen" out="herbMix"/><Monster id="zombie" sanityLoss="10" toughness="3"/>
     *        <Lock id="redDoor" key="keyRed" flag="redDoorOpen"/><Lock id="safe" code="3 1 4" flag="safeOpen" attempts="3"/>
     *        <Sequence id="bells" mistakeSanity="5"><Gimmick><Node id="low" kind="Interaction"/>…<Node id="order" kind="Sequence" count="3"/><Node id="done" kind="Flag" flag="bellsDone"/>
     *        <Wire from="low.OnUsed" to="order.In0"/>…<Wire from="order.Done" to="done.In"/></Gimmick></Sequence><Document id="diary" title="Diary" clues="knife,gloves"/>
     *        <Deduction id="culprit" answer="butler" links="knife-gloves,gloves-pantry" flag="caseSolved" wrongSanity="15"/></SurvivalHorrorCatalog>` 를 읽습니다.
     * @details 아이템은 게임의 공통 `ItemCatalog` 에 조각(`SurvivalHorrorItemFragment`)으로 둔다. 열쇠 · 조합이 가리키는 아이템은 다른 파일이라 판을 열 때 `validateItems` 가 본다.
     */
    class SW_KIT_API SurvivalHorrorCatalog : public XMLCatalog<SurvivalHorrorCatalog>
    {
        friend class XMLCatalog<SurvivalHorrorCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다. 게임 기능이 팩의 `data/horror.xml` 을 게임 범위에 건다(`GameFeatureScope::registerCatalog`). */
        static constexpr const utf8* kDataKind = "SurvivalHorrorCatalog";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<SurvivalHorrorCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".horror.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `SurvivalHorrorCatalog.cpp` 의 줄이 로더를 더한다). 팩의 `data/horror.xml` 은 경로 규칙으로 가른다. */
        static constexpr AssetTypeDef kAssetType =
            AssetTypeDef{ kDataKind, kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} }.withPathRule( AssetPathRule::game( "/data/horror.xml" ) );

        SurvivalHorrorCatalog();

        /** @brief 조합 작업대 이름(`Combine`)을 반환합니다. */
        static hashed_string getCombineStation() { return hashed_string( "Combine" ); }
        /** @brief 두 아이템(순서 무관)을 섞는 레시피를 반환합니다. 없으면 nullptr 입니다. */
        const RecipeDef* findCombine( const hashed_string& firstItem, const hashed_string& secondItem ) const;

        /** @brief 열쇠(`Lock key`)와 조합의 재료 · 결과가 @p items 에 있는지 봅니다. 없는 것마다 오류 로그를 남기고 false 입니다(판을 열지 않는다). */
        [[nodiscard]] bool              validateItems( const ItemCatalog& items ) const;
        const SurvivalHorrorMonsterDef* findMonster( const hashed_string& id ) const { return _monsterCatalog.find( id ); }
        /** @brief 자물쇠(열쇠 · 다이얼)를 찾습니다. 다이얼이면 `isDial()` 이 true 입니다. */
        const LockDef*                   findLock( const hashed_string& id ) const { return _lockCatalog.find( id ); }
        const SurvivalHorrorSequenceDef* findSequence( const hashed_string& id ) const { return _sequenceCatalog.find( id ); }
        /** @brief 순서 퍼즐의 읽은 순서 번호입니다(세션의 걸음 회로가 같은 순서다). 없으면 비어 있습니다. */
        [[nodiscard]] optional<int32>            findSequenceIndex( const hashed_string& id ) const { return _sequenceCatalog.findIndex( id ); }
        const vector<SurvivalHorrorSequenceDef>& getSequenceDefs() const { return _sequenceCatalog.getAll(); }
        const SurvivalHorrorDocumentDef*         findDocument( const hashed_string& id ) const { return _documentCatalog.find( id ); }
        const SurvivalHorrorDeductionDef*        findDeduction( const hashed_string& id ) const { return _deductionCatalog.find( id ); }
        const RecipeCatalog&                     getRecipeCatalog() const { return _recipeCatalog; }
        const SurvivalHorrorRules&               getRules() const { return _rules; }
        void                                     setRules( const SurvivalHorrorRules& rules ) { _rules = rules; }

    private:
        static constexpr const utf8* kXMLRootName = "SurvivalHorrorCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadCombine( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadSequence( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadDocument( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadDeduction( const XMLNode& node, ValidationContext& context );

    private:
        GameCatalog<SurvivalHorrorMonsterDef>   _monsterCatalog;
        GameCatalog<LockDef>                    _lockCatalog;
        GameCatalog<SurvivalHorrorSequenceDef>  _sequenceCatalog;
        GameCatalog<SurvivalHorrorDocumentDef>  _documentCatalog;
        GameCatalog<SurvivalHorrorDeductionDef> _deductionCatalog;
        RecipeCatalog                           _recipeCatalog;
        SurvivalHorrorRules                     _rules;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<SurvivalHorrorCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, SurvivalHorrorCatalog );
} // namespace sw
