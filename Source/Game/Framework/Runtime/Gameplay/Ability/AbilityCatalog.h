/**
 * @file AbilityCatalog.h
 * @brief id 로 찾는 이펙트, 어빌리티, 어빌리티 세트의 정의(`AbilityCatalog`, 공유 데이터)와 이름으로 클래스를 만드는 레지스트리(`AbilityClassRegistry`, 게임 코드)입니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Object/Prefab/PrefabAsset.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AttributeSet.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;

    class AbilityCatalog;

    /** @brief 어빌리티 클래스 하나를 만드는 함수입니다(`AbilityClassRegistry::registerAbilityClass`). */
    using AbilityFactoryFunc = unique_ptr<Ability> ( * )();
    /** @brief 어트리뷰트 세트 클래스 하나를 만드는 함수입니다(`AbilityClassRegistry::registerAttributeSetClass`). */
    using AttributeSetFactoryFunc = unique_ptr<AttributeSet> ( * )();
    /** @brief XML `<Execution class="...">` 노드로 실행 계산을 만드는 함수입니다(`AbilityCatalog::registerExecutionClass`). */
    using ExecutionFactoryFunc = shared_ptr<const IGameplayEffectExecution> ( * )( const XMLNode& node );
} // namespace sw

namespace sw
{
    /**
     * @brief 어빌리티 데이터(`<AbilityCatalog>`)의 원소마다 받는 칸입니다(파일 스키마 — 런타임 구조체로 옮기기 전의 글 그대로).
     * @details 초기값은 런타임 구조체의 초기값을 그대로 가져온다(기본값의 정본은 하나). 태그 자식 · 매개변수 · 실행 클래스의 인자는 원소마다 따로 읽는다.
     */
    REFLECT()
    struct SW_GAME_API AbilityEffectParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY()
        EffectDurationPolicy _durationPolicy{ AbilityEffectDef{}._durationPolicy };
        PROPERTY()
        Duration _durationSeconds{ Duration::fromSeconds( AbilityEffectDef{}._durationSeconds._baseValue ) };
        PROPERTY()
        float32 _secondsPerLevel{ AbilityEffectDef{}._durationSeconds._perLevel };
        PROPERTY( Min = 0.0 )
        optional<Duration> _periodSeconds{}; ///< 비면 주기 없음이다
        PROPERTY()
        bool _bExecuteOnApplication{ AbilityEffectDef{}._bExecutePeriodicOnApplication != SW_FALSE };
        PROPERTY()
        bool _bRefreshOnStack{ AbilityEffectDef{}._bRefreshDurationOnStack != SW_FALSE };
        PROPERTY( Min = 1 )
        int32 _stackLimit{ AbilityEffectDef{}._stackLimit };
        PROPERTY()
        EffectStackingPolicy _stacking{ AbilityEffectDef{}._stackingPolicy };
        PROPERTY()
        EffectStackExpirationPolicy _stackExpiration{ AbilityEffectDef{}._stackExpirationPolicy };
    };

    /** @brief 이펙트의 모디파이어(`<Modifier …/>`) 칸입니다. `backing` 은 AttributeBased, `name` 은 SetByCaller 에서 필수다(읽기가 본다). */
    REFLECT()
    struct SW_GAME_API AbilityModifierParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _attribute{};
        PROPERTY()
        AttributeModOp _op{ AbilityEffectModifier{}._op };
        PROPERTY()
        EffectMagnitudeSource _source{ AbilityEffectModifier{}._magnitudeSource };
        PROPERTY()
        float32 _magnitude{ AbilityEffectModifier{}._scalableMagnitude._baseValue };
        PROPERTY()
        float32 _perLevel{ AbilityEffectModifier{}._scalableMagnitude._perLevel };
        PROPERTY()
        float32 _coefficient{ AbilityEffectModifier{}._coefficient };
        PROPERTY()
        float32 _pre{ AbilityEffectModifier{}._preMultiplyAdditive };
        PROPERTY()
        float32 _post{ AbilityEffectModifier{}._postMultiplyAdditive };
        PROPERTY()
        hashed_string _backing{};
        PROPERTY()
        hashed_string _name{};
        PROPERTY()
        string _from{}; ///< `Target` 이면 맞는 쪽을 읽는다(그 밖은 쏜 쪽)
    };

    /** @brief 클래스 이름 하나를 받는 원소(`<Execution class>` · `<AttributeSet class>`)의 칸입니다. 실행 클래스의 인자는 그 클래스가 읽는다. */
    REFLECT()
    struct SW_GAME_API AbilityClassParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _class{};
    };

    /** @brief id 하나를 받는 원소(`<GrantAbility id>` · `<AbilitySet id>`)의 칸입니다. */
    REFLECT()
    struct SW_GAME_API AbilityIDParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
    };

    /** @brief 피해 실행(`<Execution class="Damage" setByCaller attackPowerCoefficient base/>`)의 인자입니다. 셋 다 필수다. */
    REFLECT()
    struct SW_GAME_API DamageExecutionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _class{};
        PROPERTY( Required )
        hashed_string _setByCaller{};
        PROPERTY( Required )
        float32 _attackPowerCoefficient{ 0.0f };
        PROPERTY( Required )
        float32 _base{ 0.0f };
    };

    /** @brief 게임플레이 큐 표현(`<AbilityPresentation …/>`)의 칸입니다. 프리팹 · 소리 · 흔들림 중 하나는 적는다(읽기가 본다). */
    REFLECT()
    struct SW_GAME_API AbilityPresentationParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _tag{};
        /** @brief 표현 프리팹입니다 — 저장 꼴은 GUID 참조(`AssetRefBase`, 같은 이름의 다른 칸과 저장 꼴이 같다). */
        PROPERTY()
        AssetRef<PrefabAsset> _prefab;
        PROPERTY()
        hashed_string _sound{};
        PROPERTY( Units = m )
        float3 _offset{};
        PROPERTY()
        bool _bOnRemoved{ false };
        PROPERTY()
        bool _bPositional{ true };
        /** @brief 카메라 흔들림의 크기(m)입니다. 0 이면 흔들지 않는다. 적으면 `_shakeSeconds` 도 적는다. */
        PROPERTY( Min = 0, Units = m )
        float32 _shake{ 0.0f };
        PROPERTY( Min = 0 )
        Duration _shakeSeconds{};
        /** @brief 흔들림이 거리로 약해져 사라지는 반경(m)입니다. 0 이면 거리와 무관하다. */
        PROPERTY( Min = 0, Units = m )
        float32 _shakeRadius{ 0.0f };
    };

    /** @brief 어빌리티(`<Ability id class cost cooldown retrigger activateOnGranted>`)의 칸입니다. */
    REFLECT()
    struct SW_GAME_API AbilityParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _class{};
        PROPERTY()
        hashed_string _cost{};
        PROPERTY()
        hashed_string _cooldown{};
        PROPERTY()
        bool _bRetrigger{ false };
        PROPERTY()
        bool _bActivateOnGranted{ false };
    };

    /** @brief 어빌리티 매개변수(`<Param name text|value/>`)의 칸입니다. `text` 가 없으면 `value` 를 반드시 적는다(읽기가 본다). */
    REFLECT()
    struct SW_GAME_API AbilityParamEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        optional<hashed_string> _text{};
        PROPERTY()
        optional<float32> _value{};
    };

    /** @brief 태그 자식(`<AbilityTag tag/>` 등)의 칸입니다. */
    REFLECT()
    struct SW_GAME_API AbilityTagParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _tag{};
    };

    /** @brief 세트가 어트리뷰트 하나에 주는 기본값과 범위입니다. */
    REFLECT()
    struct SW_GAME_API AbilitySetAttributeEntry
    {
        REFLECT_BODY();

        PROPERTY( Name = "name", Required )
        hashed_string _attribute{};
        PROPERTY( Name = "base" )
        float32 _baseValue{ 0.0f };
        PROPERTY( Name = "min" )
        optional<float32> _minValue{}; ///< 비면 아래로 막지 않는다
        PROPERTY( Name = "max" )
        optional<float32> _maxValue{}; ///< 비면 위로 막지 않는다
    };
} // namespace sw

namespace sw
{
    /** @brief 세트가 붙일 어트리뷰트 세트 하나입니다. */
    struct AbilitySetAttributeSetEntry
    {
        hashed_string                    _className{}; ///< `registerAttributeSetClass` 로 등록한 이름("Combat", "Generic")
        vector<AbilitySetAttributeEntry> _listAttribute{};
    };
} // namespace sw

namespace sw
{
    /** @brief 세트가 줄 어빌리티 하나입니다. */
    REFLECT()
    struct SW_GAME_API AbilitySetAbilityEntry
    {
        REFLECT_BODY();

        PROPERTY( Name = "id", Required )
        hashed_string _abilityID{};
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
        PROPERTY( Name = "input", Min = -1 )
        int32 _inputID{ constant::invalid_index::kInt32 }; ///< `AbilitySystemComponent::kNoInputID` 와 같은 값
    };
} // namespace sw

namespace sw
{
    /** @brief 세트가 시작할 때 걸 이펙트 하나입니다. */
    REFLECT()
    struct SW_GAME_API AbilitySetEffectEntry
    {
        REFLECT_BODY();

        PROPERTY( Name = "id", Required )
        hashed_string _effectID{};
        PROPERTY( Min = 1 )
        int32 _level{ 1 };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 오브젝트 한 종류에 한 번에 주는 어빌리티 세트입니다(언리얼 Lyra 의 `ULyraAbilitySet` 에 해당). 어트리뷰트 세트, 어빌리티, 시작 이펙트, 태그가 들어 있습니다.
     * @details 컴포넌트의 `_abilitySetID` 가 이 세트를 가리키면 플레이를 시작할 때 한 번 받는다. 플레이어와 몬스터 종류마다 하나씩 둔다.
     */
    struct AbilitySetDef
    {
        hashed_string                       _id{};
        vector<AbilitySetAttributeSetEntry> _listAttributeSet{};
        vector<AbilitySetAbilityEntry>      _listAbility{};
        vector<AbilitySetEffectEntry>       _listEffect{};
        TagContainer                        _looseTags{};
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 게임플레이 큐 하나가 무엇을 보여 줄지입니다(언리얼 `AbilityPresentationManager` 의 큐 태그 → 큐 노티파이에 해당). XML `<AbilityPresentation tag=… prefab=… sound=… shake=…/>`.
     * @details 큐 태그의 가장 가까운 조상 정의가 맡는다("AbilityPresentation.Hit.Fire" 정의가 없으면 "AbilityPresentation.Hit"). 프리팹은 대상 자리에 스폰하고 소리는 그 자리에서 내며, 흔들림은 그 자리에서 씬의 흔들림 채널로 낸다
     *          (카메라가 받는다 — 언리얼 GameplayCue 노티파이의 카메라 셰이크). 셋 다 비어 있는 정의는 로드 오류다. 큐는 연출 전용이라 서버(클라이언트 코드 없음)에서는 실행하지 않는다.
     */
    struct AbilityPresentationDef
    {
        TagID         _cueTag{};
        hashed_string _prefab{};               ///< 대상 자리에 스폰할 프리팹 에셋 경로(빈 이름이면 없음)
        hashed_string _soundEvent{};           ///< 대상 자리에서 낼 오디오 이벤트(빈 이름이면 없음)
        float3        _offset{};               ///< 대상 자리에서 더할 월드 오프셋
        uint8         _bOnRemoved{ SW_FALSE }; ///< 해제(`Removed`) 순간에도 낼지 여부. 기본은 걸림 · 실행 순간만
        float32       _shake{ 0.0f };          ///< 카메라 흔들림의 크기(m, 0 이면 없음)
        Duration      _shakeSeconds{};         ///< 흔들림의 길이
        float32       _shakeRadius{ 0.0f };    ///< 흔들림이 사라지는 반경(m, 0 이면 거리와 무관)
        uint8         _bPositional{ SW_TRUE }; ///< 소리를 대상 자리에서 낼지, 아니면 2D 로 낼지(`GameSound::postEvent` 의 위치 인자)
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 2) AbilityClassRegistry · AbilityCatalog
    // ------------------------------------------------------------------------------
    /**
     * @class AbilityClassRegistry
     * @brief 클래스 이름으로 어빌리티 · 어트리뷰트 세트를 만드는 레지스트리입니다. 게임 모듈의 코드(팩토리)이므로 데이터 카탈로그와 나눈다.
     * @details 소유자: 게임이 하나 들고 게임 범위에 건다(게임 인스턴스 `registerScopedSubsystem` · 게임 기능 `GameFeatureScope::emplaceService`). 컴포넌트에 따로 정하지 않았으면 이 서비스를 쓴다.
     *          키트의 클래스는 그 키트의 게임 기능이 켤 때 올리고 구독을 쥔다(`register…Class` · `GameFeatureScope::holdSubscription`) — 이름은 게임 하나에서 겹치지 않는다.
     *          예전에는 카탈로그가 팩토리를 함께 들어 카탈로그를 게임마다 사본으로 읽어야 했다 — 데이터는 공유 캐시의 한 벌(`SharedAssetCache<AbilityCatalog>`)이고 코드는 여기다.
     *          언리얼 GAS 도 어빌리티 클래스(코드)와 데이터 에셋을 나눈다(기억에 의존). 등록한 팩토리는 게임 모듈의 코드이므로 레지스트리의 수명은 게임 모듈과 같다.
     *          기본 등록: 어트리뷰트 세트는 "Generic"(`AttributeSet`, 어트리뷰트를 데이터가 정함)과 "Combat"(`CombatAttributeSet`), 어빌리티는 "ApplyEffects"(`ApplyEffectsAbility`)이다.
     */
    class SW_GAME_API AbilityClassRegistry
    {
    public:
        AbilityClassRegistry();
        ~AbilityClassRegistry();

        /**
         * @brief 어빌리티 클래스를 올리고 그 등록을 소유하는 구독을 돌려줍니다 — 풀리면 내립니다(이미 만든 어빌리티는 그대로 돈다).
         * @return 이름이 비었거나 같은 이름이 이미 있으면 알리고(`Registration.EmptyName` · `Registration.DuplicateName`) 빈 구독입니다 — 뒤에 올린 것이 앞의 것을 소리 없이 바꾸지 않게.
         */
        [[nodiscard]] Subscription registerAbilityClass( const hashed_string& className, AbilityFactoryFunc factory );
        /** @return `registerAbilityClass` 와 같은 규칙입니다. */
        [[nodiscard]] Subscription registerAttributeSetClass( const hashed_string& className, AttributeSetFactoryFunc factory );
        /** @brief 어빌리티 클래스 T 를 이름으로 등록합니다. 기본 생성자로 만듭니다. */
        template <typename T>
        [[nodiscard]] Subscription registerAbilityClass( const hashed_string& className )
        {
            static_assert( HasOwnReflectBody_v<T>, "ability class needs REFLECT( Abstract ) + REFLECT_BODY() and a getTypeInfo override - hot reload picks module abilities by type" );
            return registerAbilityClass( className, &AbilityClassRegistry::createDefault<Ability, T> );
        }
        /** @brief 어트리뷰트 세트 클래스 T 를 이름으로 등록합니다. 기본 생성자로 만듭니다. */
        template <typename T>
        [[nodiscard]] Subscription registerAttributeSetClass( const hashed_string& className )
        {
            static_assert( HasOwnReflectBody_v<T>, "attribute set class needs REFLECT( Abstract ) + REFLECT_BODY() and a getTypeInfo override - hot reload picks module sets by type" );
            return registerAttributeSetClass( className, &AbilityClassRegistry::createDefault<AttributeSet, T> );
        }

        /** @brief @p catalog 의 어빌리티 정의로 인스턴스를 만들고 설정을 줍니다. 정의나 클래스가 없으면 경고를 남기고 nullptr 을 반환합니다. */
        unique_ptr<Ability> createAbility( const AbilityCatalog& catalog, const hashed_string& abilityID ) const;
        /** @brief 등록된 이름의 어트리뷰트 세트를 만듭니다. 없으면 경고를 남기고 nullptr 입니다. */
        unique_ptr<AttributeSet> createAttributeSet( const hashed_string& className ) const;
        /** @brief 어빌리티 클래스가 등록돼 있으면 true 입니다. */
        bool hasAbilityClass( const hashed_string& className ) const;

    private:
        template <typename TBase, typename T>
        static unique_ptr<TBase> createDefault()
        {
            return unique_ptr<TBase>( make_unique<T>() );
        }

    private:
        RegistrationList<AbilityFactoryFunc>      _abilityFactories;      ///< 어빌리티 클래스 이름 → 팩토리(목록이 소유)
        RegistrationList<AttributeSetFactoryFunc> _attributeSetFactories; ///< 어트리뷰트 세트 클래스 이름 → 팩토리(목록이 소유)
    };

    /**
     * @class AbilityCatalog
     * @brief 이펙트, 어빌리티, 세트의 정의를 id 로 찾습니다. 데이터만 든다 — 클래스로 만드는 일은 `AbilityClassRegistry` 다.
     * @details 소유자: 공유 캐시(`SharedAssetCache<AbilityCatalog>`)의 한 벌을 게임 인스턴스가 쥐고 게임 범위에 건다(`GameInstance::loadRequiredCatalog`).
     *          컴포넌트에 카탈로그를 따로 정하지 않았으면 이 서비스를 쓴다.
     *
     *          실행 계산: 이펙트를 읽을 때 `<Execution class="...">` 를 만든다 — 그 어휘("Damage", `DamageExecution`)는 읽기의 일부라 카탈로그가 든다.
     *
     *          데이터(파일은 공유 캐시, 글은 `loadFromDetachedText`): 루트 `<AbilityCatalog>` 아래에 `<AbilityEffect>`, `<Ability>`, `<AbilitySet>` 을 둔다.
     *          파일 안의 순서와 상관없이 이펙트, 어빌리티, 세트 순으로 읽는다. 그래서 비용 이펙트나 쿨다운 이펙트 같은 참조가 앞에 있지 않아도 된다.
     *          읽을 때마다 새 카탈로그에 읽어 통째로 바꾼다(`StagedRead`). 앞 글과 합치지 않는다. 한 글 안에서 같은 종류 id 를 두 번 적으면 오류이고 그 글은 읽히지 않는다(`GameDataXML.DuplicateID`).
     *          연결(비용 · 쿨다운 이펙트, 부여 어빌리티, 세트의 어빌리티 · 이펙트)은 참조 표(`engine/settings/datacatalogreferences.xml`)가 보고 없으면 로드 실패다.
     */
    class SW_GAME_API AbilityCatalog : public XMLCatalog<AbilityCatalog>
    {
        friend class XMLCatalog<AbilityCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(캐시 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeKindPath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataKind = "abilities";
        /** @brief 이 데이터 종류입니다(등록은 `AbilityCatalog.cpp` 의 공유 캐시 줄이 로더를 더한다). 공유 캐시의 종류 이름이 이 정의의 이름이다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makeDataFile( kDataKind, AssetPathRule::game( "/data/abilities.xml" ), {} );

        AbilityCatalog();
        ~AbilityCatalog();

        // --------------------------------------------------------------------------
        // 정의. 코드로 추가한다
        // --------------------------------------------------------------------------
        // 이펙트 · 어빌리티 · 세트의 add 는 `GameCatalog::tryAdd` 다. id(큐는 태그)가 비었으면 `InvalidArgument`, 이미 있으면 `AlreadyExists`(대상은 id)이고 앞 정의를 바꾸지 않는다.
        // 다시 읽을 때는 `clearDefinitions` 뒤에 더한다. 데이터 읽기는 이 오류를 검사 문맥에 적어(`GameDataXML.DuplicateID`) 그 글의 로드를 실패시킨다.

        /** @brief 이펙트 정의를 추가하고 그 정의를 돌려줍니다. */
        [[nodiscard]] expected<shared_ptr<const AbilityEffectDef>> addEffect( const AbilityEffectDef& def );
        /** @brief 어빌리티 정의를 추가하고 그 번호(읽은 순서)를 돌려줍니다. */
        [[nodiscard]] expected<int32> addAbility( const AbilityDef& def ) { return _abilities.tryAdd( def ); }
        /** @brief 어빌리티 세트를 추가하고 그 번호(읽은 순서)를 돌려줍니다. */
        [[nodiscard]] expected<int32> addAbilitySet( const AbilitySetDef& def ) { return _abilitySets.tryAdd( def ); }
        /** @brief 큐 정의를 추가하고 그 번호(읽은 순서)를 돌려줍니다. id 는 큐 태그다. */
        [[nodiscard]] expected<int32> addCue( const AbilityPresentationDef& def ) { return _cues.tryAdd( def ); }

        // --------------------------------------------------------------------------
        // 데이터. XML 로 읽는다
        // --------------------------------------------------------------------------
        /** @brief 정의를 모두 지웁니다. 실행 계산 어휘는 그대로 둡니다. */
        void clearDefinitions();

        // --------------------------------------------------------------------------
        // 찾기와 만들기
        // --------------------------------------------------------------------------
        shared_ptr<const AbilityEffectDef> findEffect( const hashed_string& effectID ) const;
        const AbilityDef*                  findAbility( const hashed_string& abilityID ) const;
        const AbilitySetDef*               findAbilitySet( const hashed_string& setID ) const;
        /** @brief 어느 세트의 어트리뷰트 세트든 @p attribute 를 적었으면 true 입니다. 데이터가 어트리뷰트를 정하므로 이름을 읽는 쪽(지역의 식)이 읽을 때 철자를 이것과 대조한다. */
        [[nodiscard]] bool hasAttribute( const hashed_string& attribute ) const;
        /** @brief @p cueTag 나 그 가장 가까운 조상 태그의 큐 정의입니다. 없으면 nullptr 입니다(그 큐는 연출 없이 이벤트만 나간다). */
        const AbilityPresentationDef* findCue( TagID cueTag ) const;

        uint32 getEffectCount() const { return static_cast<uint32>( _effects.getCount() ); }
        uint32 getAbilityCount() const { return static_cast<uint32>( _abilities.getCount() ); }
        uint32 getAbilitySetCount() const { return static_cast<uint32>( _abilitySets.getCount() ); }
        uint32 getCueCount() const { return static_cast<uint32>( _cues.getCount() ); }

    private:
        /** @brief `<AbilityCatalog>` 루트 하나를 읽습니다. 읽은 정의 수를 반환합니다. */
        static constexpr const utf8* kXMLRootName = "AbilityCatalog"; ///< 루트 원소(`XMLCatalog`)
        /** @brief 실행 계산 클래스를 이름으로 등록합니다(생성자가 기본 어휘를 올린다). */
        void                 registerExecutionClass( const hashed_string& className, ExecutionFactoryFunc factory );
        XMLElementReadResult loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool   loadEffect( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool   loadAbility( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool   loadAbilitySet( const XMLNode& node, ValidationContext& context );
        [[nodiscard]] bool   loadCue( const XMLNode& node, ValidationContext& context );
        /** @brief `<AbilityEffect>` 하나를 읽습니다. */
        [[nodiscard]] bool readEffect( const XMLNode& node, ValidationContext& context, AbilityEffectDef& outDef ) const;
        /** @brief `<Ability>` 하나를 읽습니다. */
        [[nodiscard]] bool readAbility( const XMLNode& node, ValidationContext& context, AbilityDef& outDef ) const;
        /** @brief `<AbilitySet>` 하나를 읽습니다. */
        [[nodiscard]] bool readAbilitySet( const XMLNode& node, ValidationContext& context, AbilitySetDef& outDef ) const;
        /** @brief `<AbilityPresentation>` 하나를 읽습니다. */
        [[nodiscard]] static bool readCue( const XMLNode& node, ValidationContext& context, AbilityPresentationDef& outDef );
        /** @brief 이펙트 id 로 정의를 찾습니다. id 가 비어 있으면 nullptr 이고, 정의가 없으면 경고를 남기고 nullptr 입니다. */
        shared_ptr<const AbilityEffectDef> resolveEffectReference( const utf8* pEffectID, const utf8* pOwnerID, string_view sourceName ) const;

    private:
        /** @brief 이펙트 한 줄입니다. 정의는 공유 포인터로 준다(카탈로그를 다시 읽어도 쥔 쪽의 정의가 산다). */
        struct EffectEntry
        {
            hashed_string                      _id{};
            shared_ptr<const AbilityEffectDef> _pDef{};
        };

    private:
        GameCatalog<EffectEntry>                                                                 _effects;
        GameCatalog<AbilityDef>                                                                  _abilities;
        GameCatalog<AbilitySetDef>                                                               _abilitySets;
        GameCatalog<AbilityPresentationDef, GameCatalogNoBase, &AbilityPresentationDef::_cueTag> _cues; ///< 큐 태그 → 정의
        unordered_map<hashed_string, ExecutionFactoryFunc>                                       _mapExecutionFactory;
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<AbilityCatalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, AbilityCatalog );
} // namespace sw
