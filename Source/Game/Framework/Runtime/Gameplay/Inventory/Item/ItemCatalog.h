/**
 * @file ItemCatalog.h
 * @brief 아이템 정의입니다. 분류, 겹침 수, 무게, 값, 희귀도, 장비 슬롯, 내구도, 태그, 능력치, 사용 효과와 키트가 붙이는 조각(`ItemFragmentRegistration`)을 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/EquipmentCondition.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/GridInventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemOptionDef.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/EvolutionDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct AbilityEffectDef;

    /**
     * @struct ItemFragmentRegistration
     * @brief 아이템 조각 형식 하나의 등록 줄입니다. `<Item>` 의 자식 원소 이름이 형식 이름이고, 읽기는 그 형식의 정의 구조체(`REFLECT`, 손 읽기면 `load`)로 한다.
     * @details 언리얼 Lyra `ULyraInventoryItemFragment` 의 자리다. 키트는 자기 조각 형식을 .cpp 에서 `SW_GAME_ITEM_FRAGMENT` 한 줄로 올리고, 아이템은 공통 `ItemCatalog` 하나에 모인다.
     *          조각 형식은 `static constexpr const utf8* kFragmentName` 을 둔다. 이름은 등록부가 대소문자를 무시하고 겹침을 거절하므로 이름 하나가 형식 하나를 가리킨다.
     *          새 조각 이름은 `ItemCatalog.cpp` 의 선언 표(`kArrDeclaredFragment`)에도 적는다. 키트 DLL 이 없는 바이너리는 그 표로 오타와 안 올라온 키트의 조각을 가른다.
     */
    struct SW_GAME_API ItemFragmentRegistration
    {
        static constexpr const utf8* kEntryType = "ItemFragment";
        /** @brief 자식 원소 하나를 새 조각 값으로 읽습니다. 틀리면 @p context 에 오류를 적고 빈 포인터입니다. */
        using ReadFunction = shared_ptr<const void> ( * )( const XMLNode& node, ValidationContext& context );

        const utf8*  _pElementName{ nullptr };
        ReadFunction _pfnRead{ nullptr }; ///< nullptr 면 이름만 올린 조각이다(`SW_GAME_ITEM_FRAGMENT_NAME_ONLY`) — 읽지 않고 원문으로 맡는다

        const utf8* getEntryName() const { return _pElementName; }
        /** @brief 원소 이름 → 조각 형식 표입니다(GameFramework 이미지의 함수 정적). */
        static LockedRegistrationList<const ItemFragmentRegistration>& getEntries();

        /** @brief @p TFragment 의 읽기입니다(`SW_GAME_ITEM_FRAGMENT` 가 등록 줄에 넣는다). */
        template <typename TFragment>
        static shared_ptr<const void> readFragment( const XMLNode& node, ValidationContext& context )
        {
            auto [fragment, bValid] = GameDataXML::readLeafDef<TFragment>( node, context );
            if ( bValid == false )
                return {};
            return make_shared<TFragment>( std::move( fragment ) );
        }
    };

    /** @brief 원소 이름 → 조각 형식 표입니다. */
    using ItemFragmentRegistry = NamedEntryRegistry<ItemFragmentRegistration>;

    /** @brief `SW_GAME_ITEM_FRAGMENT` 가 두는 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( ItemFragmentAutoRegister, ItemFragmentRegistration );

    /** @brief 아이템 하나에 붙은 조각입니다. 값의 형식은 `_pType` 이 안다(`ItemDef::findFragment`). */
    struct ItemFragmentSlot
    {
        const ItemFragmentRegistration* _pType{ nullptr };
        shared_ptr<const void>          _pValue{}; ///< 정의끼리 복사해도 값은 한 벌이다(읽은 뒤 바뀌지 않는다)
    };

    /**
     * @brief 선언 표에는 있지만 등록한 키트가 이 프로세스에 올라오지 않은 조각의 원문입니다. 런타임은 보지 않고, 다시 쓸 때 `_xmlText` 를 그대로 쓴다.
     * @details 유니티 SerializeReference 의 missing type 처럼 원문을 맡아 아이템을 살린다. 에디터 · 서버 · 다른 게임 모드가 공통 *.items.xml 을 읽어도 아이템이 빠지지 않는다.
     */
    struct ItemOpaqueFragment
    {
        string _elementName; ///< 원소 이름(조각 형식 이름)
        string _xmlText;     ///< 원소 원문(`XMLNode::toString`)
    };

    /** @brief 격자 가방(`GridInventory`)에서 차지하는 칸입니다. 적지 않은 아이템은 1x1 이고, 겹침 수는 `ItemDef::_maxStack` 이다. */
    REFLECT()
    struct SW_GAME_API ItemGridShape
    {
        REFLECT_BODY();

        static constexpr const utf8* kFragmentName = "GridShape";

        PROPERTY( Name = "w", Min = 1, Max = 8 )
        int32 _width{ 1 };
        PROPERTY( Name = "h", Min = 1, Max = 8 )
        int32 _height{ 1 };
    };

    /** @brief 장착 조건(`<Requires …/>`)의 칸입니다. `set` · `equippedTag` · `characterTag` · `bodyShape` 중 정확히 하나를 적는다(읽기가 본다). 몸 모양은 이름 목록이라 손으로 푼다. */
    REFLECT()
    struct SW_GAME_API EquipmentRequiresParams
    {
        REFLECT_BODY();

        PROPERTY()
        optional<hashed_string> _set{};
        PROPERTY( Min = 0 )
        int32 _pieces{ 0 }; ///< 적지 않으면 세트를 다 갖춘 조건이다
        PROPERTY()
        optional<string> _equippedTag{};
        PROPERTY()
        optional<string> _characterTag{};
        PROPERTY( Name = "bodyShape" )
        vector<hashed_string> _listBodyShape{};
    };

    /** @brief 강화에 실패했을 때 장비 개체에 일어나는 일입니다. */
    ENUM()
    enum class EnhanceFailResult : uint8
    {
        Keep,      ///< 재료 · 비용만 잃는다
        Downgrade, ///< 한 단계 내려간다
        Destroy,   ///< 장비가 사라진다(끼운 것은 가방으로 돌아온다)
    };

    /** @brief 강화 한 단계(`<Level success gold fail><Stats/><Material item count/><Salvage item count/></Level>`)입니다. N 번째 줄이 +N 이다. */
    REFLECT()
    struct SW_GAME_API EnhanceLevelDef
    {
        REFLECT_BODY();

        StatBlock     _stats{};     ///< 이 단계 장비가 더 갖는 능력치(누적이 아니라 이 단계의 전체 값)
        ItemStackList _materials{}; ///< 이 단계로 올리는 데 드는 재료
        ItemStackList _salvage{};   ///< 이 단계 장비를 분해하면 아이템의 분해 결과에 더 나오는 것
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _success{ 0.0f };
        /** @brief 이 단계에서 한 번 실패할 때마다 다음 시도의 성공 확률에 더하는 값입니다(검은사막 강화 스택을 장비가 든다). */
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _pity{ 0.0f };
        PROPERTY()
        EnhanceFailResult _fail{ EnhanceFailResult::Keep };
        PROPERTY( Min = 0 )
        int32 _gold{ 0 }; ///< 플레이어 지갑의 통화(`WalletComponent::getCurrency`) 비용. 유료 재화와 잇지 않는다

        /** @brief 지금까지 @p failCount 번 실패한 장비의 성공 확률(0..1)입니다. 굴림과 화면 표시가 이것 하나를 봅니다. */
        float32 computeChance( int32 failCount ) const
        {
            const float32 chance = _success + _pity * static_cast<float32>( failCount );
            return chance < 1.0f ? chance : 1.0f;
        }
    };

    /** @brief 강화 표(`<EnhanceTable id><Level/>…</EnhanceTable>`)입니다. 아이템의 `enhance` 가 가리킨다. */
    REFLECT()
    struct SW_GAME_API EnhanceTableDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string           _id{};
        vector<EnhanceLevelDef> _listLevel{};
    };

    /** @brief 장비 능력치 이름과 어빌리티 어트리뷰트의 대응(`<StatAttribute id="armor" attribute="Armor"/>`)입니다. 낀 장비의 합이 그 어트리뷰트에 더해진다. */
    REFLECT()
    struct SW_GAME_API ItemStatAttributeDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{}; ///< `<Stats>` 의 능력치 이름
        PROPERTY( Required )
        hashed_string _attribute{};
    };

    /** @brief 아이템 한 종류입니다. 분류, 장비 슬롯, 태그는 문자열 id 이므로 장르마다 자유롭게 정합니다. */
    REFLECT()
    struct SW_GAME_API ItemDef
    {
        REFLECT_BODY();

        static constexpr int32 kNoTransferLimit = -1; ///< `_transferLimit` 이 이 값이면 몇 번이든 넘긴다

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        hashed_string _category{}; ///< "Weapon", "Food", "Material" 등. 정렬과 필터에 쓴다
        PROPERTY( Name = "slot" )
        hashed_string _equipSlot{}; ///< 낄 수 있는 슬롯 종류("Head", "Ring"). 비어 있으면 장비가 아니다
        PROPERTY()
        CatalogKey<AbilityEffectDef> _useEffect{}; ///< 쓰면 쓴 캐릭터에 거는 어빌리티 카탈로그의 이펙트(`CharacterEquipmentComponent`)
        PROPERTY( Name = "visual" )
        hashed_string _visualID{}; ///< 아이템 외형 id(`ItemVisualCatalog`). 게임플레이 정의와 따로 둔 외형이며, 비어 있으면 보이지 않는다
        PROPERTY()
        string _name{};
        PROPERTY()
        string _description{}; ///< 툴팁 설명(현지화 키이거나 원문). 비면 툴팁은 이름과 수치만 보인다
        PROPERTY( Name = "tags" )
        vector<TagID>              _listTag{}; ///< 태그 등록 표에 선언된 태그만 읽힌다(`Armor.Heavy`)
        StatBlock                  _stats{};
        vector<EquipmentCondition> _listEquipCondition{}; ///< 끼려면 모두 맞아야 하는 조건(`<Requires>`)
        PROPERTY( Min = 0.0 )
        float32 _weight{ 0.0f };
        PROPERTY( Name = "durability", Min = 0.0 )
        float32 _maxDurability{ 0.0f }; ///< 0 이면 닳지 않는다
        PROPERTY( Min = 1 )
        int32 _maxStack{ 1 };
        PROPERTY( Min = 0 )
        int32 _value{ 0 }; ///< 팔 때 값
        PROPERTY()
        int32 _rarity{ 0 };
        PROPERTY( Min = 0 )
        int32 _quality{ 0 }; ///< 이 아이템의 품질 하한(큰 달걀은 1). 묶음마다의 품질은 `InventorySlot::_quality` 이고 조건은 `computeQuality` 로 읽는다
        PROPERTY( Name = "uniqueEquip" )
        hashed_string _uniqueEquipGroup{}; ///< 같은 값의 장비는 하나만 낀다(데스티니 2 의 경이 무기 · 방어구). 비면 제한이 없다
        PROPERTY( Name = "contentRule" )
        hashed_string _contentRule{}; ///< 연령 등급 규칙 id(`content.alcoholTobacco`). 규칙이 꺼진 기기는 사기 · 쓰기 · 끼기를 거절한다
        PROPERTY()
        EquipBreakPolicy _breakPolicy{ EquipBreakPolicy::UnequipTogether }; ///< 조건이 깨질 때
        PROPERTY( Name = "wornEffects" )
        vector<CatalogKey<AbilityEffectDef>> _listWornEffect{}; ///< 낀 동안 거는 지속 이펙트(버프 · `<GrantAbility>`). 끼운 아이템(보석 · 룬)의 것은 그것을 담은 장비를 낀 동안 걸린다
        PROPERTY( Name = "sockets" )
        vector<hashed_string> _listSocket{}; ///< 장비의 어빌리티 칸 종류(칸 번호 순서). 같은 `socketType` 의 아이템만 끼운다
        PROPERTY()
        hashed_string _socketType{}; ///< 칸에 끼우는 아이템(보석 · 룬 · 전기)의 종류
        PROPERTY( Name = "enhance" )
        hashed_string _enhanceTableID{}; ///< 강화 표(`<EnhanceTable>`). 비면 강화할 수 없다
        PROPERTY( Name = "options", Min = 0 )
        int32 _optionCount{ 0 }; ///< 재설정이 붙이는 부옵션 줄 수. 0 이면 부옵션이 없는 아이템이다
        PROPERTY( Name = "rerollGold", Min = 0 )
        int32 _rerollGold{ 0 }; ///< 재설정 한 번의 게임 안 통화 비용
        PROPERTY( Name = "bound" )
        bool _bBound{ false }; ///< 귀속. 버리거나 거래할 수 없다
        PROPERTY( Name = "transferLimit", Min = -1 )
        int32                      _transferLimit{ kNoTransferLimit }; ///< 온라인 장비 개체가 다른 계정으로 넘어갈 수 있는 횟수(메이플스토리의 교환 가능 횟수)
        vector<EvolutionDef>       _listEvolution{};                   ///< 진화 분기(`<Evolve>`). 레벨 조건은 강화 단계다
        vector<ItemOptionDef>      _listChoice{};                      ///< 부옵션 후보(`<Option id weight min max/>`)
        ItemStackList              _salvage{};                         ///< 분해하면 나오는 재료(`<Salvage item count/>`). 없으면 분해할 수 없다
        vector<ItemFragmentSlot>   _listFragment{};                    ///< 키트가 붙인 조각(`<Item>` 의 자식 원소, 형식마다 하나까지)
        vector<ItemOpaqueFragment> _listOpaqueFragment{};              ///< 키트가 올라오지 않아 읽지 못한 조각의 원문

        /** @brief @p TFragment 조각입니다. 붙어 있지 않으면 nullptr 입니다. */
        template <typename TFragment>
        const TFragment* findFragment() const
        {
            for ( const ItemFragmentSlot& slot : _listFragment )
            {
                if ( string_view( slot._pType->_pElementName ) == string_view( TFragment::kFragmentName ) )
                    return static_cast<const TFragment*>( slot._pValue.get() );
            }
            return nullptr;
        }
        /** @brief 태그 중 하나가 @p parentTag 이거나 그 하위 태그이면 true 입니다(`Armor.Heavy` 는 `Armor` 의 하위). */
        bool hasTagUnder( TagID parentTag ) const;
        /** @brief 품질 @p stackQuality(`InventorySlot::_quality`)인 이 아이템 묶음의 품질입니다. 정의의 하한과 묶음의 품질 중 높은 쪽이고, 품질 조건은 모두 이 값을 봅니다. */
        int32 computeQuality( int32 stackQuality ) const { return _quality > stackQuality ? _quality : stackQuality; }
        /** @brief `hasTagUnder` 이면서 품질 @p stackQuality 인 묶음의 품질(`computeQuality`)이 @p minQuality 이상이면 true 입니다(태그로 고르는 재료 · 선물). */
        bool matchesTag( TagID parentTag, int32 minQuality, int32 stackQuality ) const { return computeQuality( stackQuality ) >= minQuality && hasTagUnder( parentTag ); }
        bool hasEquipConditions() const { return _listEquipCondition.empty() == false; }
        bool isEquipment() const { return _equipSlot.empty() == false; }
        /** @brief 한 개마다 상태(내구도 · 부옵션 · 칸 · 강화 · 진화 · 이전 횟수)가 생기면 true 입니다. 온라인 서버는 이런 아이템을 개수가 아니라 장비 개체로 발행합니다. */
        bool hasInstanceData() const
        {
            const bool bGrows   = _enhanceTableID.empty() == false || _listEvolution.empty() == false;
            const bool bFitted  = _listSocket.empty() == false || _optionCount > 0;
            const bool bLimited = _maxDurability > 0.0f || _transferLimit >= 0;
            return bGrows || bFitted || bLimited;
        }
        /** @brief 이 장비의 어빌리티 칸 @p socket 에 @p socketed 를 끼울 수 있는 종류인지입니다. */
        bool canSocket( int32 socket, const ItemDef& socketed ) const;
        /** @brief 상점 비교 툴팁(WoW · 디아블로의 `+3` · `-1`)입니다. @p pCurrent 를 낀 자리에 이 아이템을 끼면 바뀌는 능력치를 "attack +3, armor -1" 꼴로 냅니다. 같으면 빈 글입니다. */
        string describeStatDelta( const ItemDef* pCurrent ) const;
    };

    /**
     * @class ItemCatalog
     * @brief `<ItemCatalog><Item id="sword" category="Weapon" slot="MainHand" maxStack="1" weight="3" value="40" rarity="1" durability="100"
     *        tags="Metal,Blade" useEffect="" visual="sword_iron" breakPolicy="KeepHidden"><Stats attack="12"/><Requires set="KnightSet" pieces="2"/></Item></ItemCatalog>`
     *        를 읽습니다.
     * @details `<Requires>` 하나는 속성 하나이고 조건 하나이다. 속성은 `set="S"`(세트 완성), `set="S" pieces="n"`, `equippedTag="T"`, `characterTag="T"`, `bodyShape="A,B"` 중 하나이다.
     *          세트 이름이 실제로 있는지와 조건 순환은 세트를 아는 쪽(`AppearanceDatabase`)이 검사한다.
     *          `Stats` · `Requires` 밖의 자식 원소는 조각이다. 등록된 조각(`SW_GAME_ITEM_FRAGMENT`)은 읽고, 선언 표에 있지만 키트가 올라오지 않은 조각은 원문으로 맡는다(`ItemOpaqueFragment`).
     *          선언 표에 없는 원소(오타), 같은 조각 둘, 틀린 조각, 선언 표에 없는 등록 조각은 그 아이템을 넣지 않는 오류다.
     */
    class SW_GAME_API ItemCatalog : public GameCatalog<ItemDef, XMLCatalog<ItemCatalog>>
    {
        friend class XMLCatalog<ItemCatalog>;

    public:
        ItemCatalog();

        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "items";
        /** @brief 이 에셋 종류입니다(등록은 `ItemCatalog.cpp` 의 줄이 로더를 더한다). 타입 있는 참조 `AssetRef<ItemCatalog>` 가 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        /** @brief 겹침 수입니다. 알 수 없는 아이템은 1 입니다. */
        int32 getMaxStack( const hashed_string& id ) const;
        /** @brief 귀속(`ItemDef::_bBound`)인지입니다. 버림 · 거래 · 택배 · 노점처럼 물건이 주인을 떠나는 길은 이것을 봅니다. 알 수 없는 아이템은 false 입니다. */
        bool isBound( const hashed_string& id ) const
        {
            const ItemDef* pDef = find( id );
            return pDef != nullptr && pDef->_bBound;
        }
        /** @brief 아이템 @p id 의 @p TFragment 조각입니다. 아이템이 없거나 조각이 없으면 nullptr 입니다. */
        template <typename TFragment>
        const TFragment* findFragment( const hashed_string& id ) const
        {
            const ItemDef* pDef = find( id );
            return pDef != nullptr ? pDef->findFragment<TFragment>() : nullptr;
        }
        /** @brief 기반 `GridInventory` 에 넘길 모양 조회입니다(`GridShape` 조각, 없으면 1x1 · 겹침은 `_maxStack`). 이 카탈로그를 빌리므로 가방보다 오래 살아야 합니다. */
        GridInventory::ShapeDelegate makeShapeLookup() const;

        /** @brief @p def 의 강화 표가 가진 단계 수입니다. 표가 없으면 0 입니다. */
        int32 countEnhanceLevels( const ItemDef& def ) const;
        /** @brief 강화 단계 @p level(+1 부터)의 줄입니다. 0 이하 · 표 없음 · 표를 넘는 단계면 nullptr 입니다. */
        const EnhanceLevelDef* findEnhanceLevel( const ItemDef& def, int32 level ) const;
        /** @brief 능력치 → 어트리뷰트 대응 목록입니다. */
        const vector<ItemStatAttributeDef>& getStatAttributes() const { return _statAttributeCatalog.getAll(); }
        /**
         * @brief 아이템 · 강화 단계의 능력치 이름이 모두 @p listName 안인지 봅니다. 아닌 것마다 오류 로그를 남기고 false 입니다.
         * @details 한 게임만 쓰는 표에 부른다. 여러 게임이 함께 쓰는 표(`common.items.xml`)는 저마다 다른 이름을 읽으므로 부르지 않는다.
         */
        [[nodiscard]] bool validateStatNames( vector_reference<const utf8* const> listName ) const;

    private:
        static constexpr const utf8* kXMLRootName = "ItemCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadItem( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool           loadEnhanceTable( const XMLNode& node, ValidationContext& context );

    private:
        XMLCatalogFieldList<ItemCatalog>  _elementRows{};
        GameCatalog<EnhanceTableDef>      _enhanceCatalog{};
        GameCatalog<ItemStatAttributeDef> _statAttributeCatalog{ _elementRows.addUncounted<&ItemCatalog::_statAttributeCatalog>( "StatAttribute" ) };
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ItemCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, ItemCatalog );
} // namespace sw

/**
 * @brief 아이템 조각 형식 @p TFragment(`kFragmentName` · `REFLECT` 정의 구조체)를 그 .cpp 에서 등록합니다(`namespace sw` 안, 파일 범위).
 * @param varName 파일 안에서 유일한 이름 조각
 */
#define SW_GAME_ITEM_FRAGMENT( varName, TFragment ) \
    SW_STATIC_REGISTRATION( itemFragment, ::sw::ItemFragmentRegistration, ::sw::ItemFragmentAutoRegister, varName, TFragment::kFragmentName, &::sw::ItemFragmentRegistration::readFragment<TFragment> )

/**
 * @brief 읽기 함수 없이 조각 이름 @p elementName 만 올립니다(`namespace sw` 안, 파일 범위). 읽기는 그 조각을 원문으로 맡는다(`ItemOpaqueFragment`).
 * @details 선언 표(`ItemCatalog.cpp`)에 없는 이름을 '선언했지만 키트가 올라오지 않은 조각' 으로 쓰는 테스트가 자기 파일에서 올린다.
 */
#define SW_GAME_ITEM_FRAGMENT_NAME_ONLY( varName, elementName ) \
    SW_STATIC_REGISTRATION( itemFragment, ::sw::ItemFragmentRegistration, ::sw::ItemFragmentAutoRegister, varName, elementName, nullptr )
