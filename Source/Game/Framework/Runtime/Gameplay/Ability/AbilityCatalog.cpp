#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct AbilityCatalogInternal
        {
            /** @brief `<X tag="A.B"/>` 자식들을 컨테이너에 추가합니다. 태그 속성이 비어 있는 노드는 건너뜁니다. */
            static void readTagChildren( const XMLNode& parent, const utf8* pChildName, TagContainer& outTags, ValidationContext& context )
            {
                for ( XMLNode child = parent.findChild( pChildName ); child; child = child.findNextSibling( pChildName ) )
                {
                    auto [params, bParamsRead] = XMLFields::readProperties<AbilityTagParams>( child, context );
                    if ( bParamsRead == false || params._tag.empty() )
                        continue;
                    const optional<TagID> tag = TagRegistry::find( params._tag );
                    if ( tag.has_value() == false )
                    {
                        context.addError( "AbilityCatalog.TagUndeclared", "<%# tag=\"%#\"> is not declared in the tag tables (<pack>/data/tags.xml)", pChildName, params._tag.c_str() );
                        continue;
                    }
                    outTags.addTag( *tag );
                }
            }

            /** @brief 이펙트의 태그 자식과 `<GrantAbility>` 를 읽고 즉시 이펙트에 줄 동안 항목이 없는지 확인합니다. 어긋나면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool readEffectTagsAndGrants( const XMLNode& node, const utf8* pID, ValidationContext& context, AbilityEffectDef& outDef )
            {
                readTagChildren( node, "AssetTag", outDef._assetTags, context );
                readTagChildren( node, "GrantedTag", outDef._grantedTags, context );
                readTagChildren( node, "RequiredTag", outDef._applicationRequiredTags, context );
                readTagChildren( node, "BlockedTag", outDef._applicationBlockedTags, context );
                readTagChildren( node, "RemoveEffectsWithTag", outDef._removeEffectsWithTags, context );
                readTagChildren( node, "Cue", outDef._cueTags, context );
                readTagChildren( node, "OngoingRequiredTag", outDef._ongoingRequiredTags, context );
                for ( XMLNode grantNode = node.findChild( "GrantAbility" ); grantNode; grantNode = grantNode.findNextSibling( "GrantAbility" ) )
                {
                    auto [grant, bGrantRead] = XMLFields::readProperties<AbilityIDParams>( grantNode, context );
                    if ( bGrantRead == false )
                    {
                        context.addError( "AbilityCatalog.EffectGrantAbilityWithoutId", "effect '%#' has a <GrantAbility> without an id - skipped", pID );
                        return false;
                    }
                    outDef._listGrantedAbility.push_back( grant._id );
                }
                // 즉시 이펙트는 걸려 있지 않으므로 줄 동안이 없다 — 적은 것을 조용히 버리지 않고 오류로 둔다.
                const bool bInstantWithLasting = outDef._durationPolicy == EffectDurationPolicy::Instant &&
                                                 ( outDef._listGrantedAbility.empty() == false || outDef._ongoingRequiredTags.getTagCount() > 0 );
                if ( bInstantWithLasting )
                {
                    context.addError( "AbilityCatalog.EffectInstantButGrantAbility", "effect '%#' is Instant but has <GrantAbility> or <OngoingRequiredTag> - skipped", pID );
                    return false;
                }
                return true;
            }

            /** @brief `<Modifier>` 하나를 읽습니다. 어트리뷰트가 없거나 열거형 이름을 알 수 없으면 경고를 남기고 false 를 반환합니다. */
            [[nodiscard]] static bool readModifier( const XMLNode& node, const utf8* pEffectID, ValidationContext& context, AbilityEffectModifier& outModifier )
            {
                // 칸 · 열거 이름은 AbilityModifierParams 의 PROPERTY 가 본다. 깨진 칸은 그 모디파이어를 넣지 않는 오류다.
                auto [params, bParamsRead] = XMLFields::readProperties<AbilityModifierParams>( node, context );
                if ( bParamsRead == false )
                {
                    context.addError( "AbilityCatalog.EffectModifierInvalidParams", "effect '%#' has a <Modifier> with invalid fields - skipped", pEffectID );
                    return false;
                }
                outModifier._attribute                    = params._attribute;
                outModifier._op                           = params._op;
                outModifier._magnitudeSource              = params._source;
                outModifier._scalableMagnitude._baseValue = params._magnitude;
                outModifier._scalableMagnitude._perLevel  = params._perLevel;
                outModifier._coefficient                  = params._coefficient;
                outModifier._preMultiplyAdditive          = params._pre;
                outModifier._postMultiplyAdditive         = params._post;
                outModifier._backingAttribute             = params._backing; // 아래에서 AttributeBased 일 때 필수로 확인한다
                outModifier._setByCallerName              = params._name;    // 아래에서 SetByCaller 일 때 필수로 확인한다
                outModifier._bFromSource                  = StringUtil::equals( params._from, "Target" ) ? SW_FALSE : SW_TRUE;

                const bool bMissingBacking = outModifier._magnitudeSource == EffectMagnitudeSource::AttributeBased && outModifier._backingAttribute.empty();
                if ( bMissingBacking )
                {
                    context.addWarning( "AbilityCatalog.EffectAttributeBasedModifierNo", "effect '%#' AttributeBased modifier on '%#' has no backing attribute - skipped", pEffectID,
                                        outModifier._attribute.c_str() );
                    return false;
                }
                const bool bMissingCallerName = outModifier._magnitudeSource == EffectMagnitudeSource::SetByCaller && outModifier._setByCallerName.empty();
                if ( bMissingCallerName )
                {
                    context.addWarning( "AbilityCatalog.EffectSetByCallerModifierNo", "effect '%#' SetByCaller modifier on '%#' has no name - skipped", pEffectID,
                                        outModifier._attribute.c_str() );
                    return false;
                }
                return true;
            }

            /** @brief 노드의 매개변수로 "Damage" 실행 계산을 만듭니다. 세 매개변수는 필수이고, 빠지거나 깨졌으면 오류를 남기고 nullptr 입니다. */
            static shared_ptr<const IGameplayEffectExecution> createDamageExecution( const XMLNode& node )
            {
                // 실행 계산 팩토리는 표에 든 함수(`ExecutionFactoryFunc`)라 문서의 문맥을 받지 못한다 — 이 읽기의 판정을 여기서 낸다.
                ValidationContext context( "AbilityCatalog" );
                auto [params, bRead] = XMLFields::readProperties<DamageExecutionParams>( node, context ); // 세 인자 모두 필수
                (void)context.report();
                if ( bRead == false )
                    return nullptr;
                shared_ptr<DamageExecution> pExecution = make_shared<DamageExecution>();
                pExecution->setParameters( params._setByCaller, params._attackPowerCoefficient, params._base );
                return pExecution;
            }

            /**
             * @brief 키가 비었거나 이미 있으면 넣지 않고 오류입니다(`GameCatalog::tryAdd` 와 같은 판정 · 같은 오류 꼴). 앞 정의를 바꾸지 않는다.
             * @param pKeyText 오류에 싣는 키의 글입니다.
             */
            template <typename TMap, typename TValue>
            [[nodiscard]] static expected<void> addUnique( TMap& inoutMap, const typename TMap::key_type& key, bool bEmptyKey, const utf8* pKeyText, const TValue& value )
            {
                if ( bEmptyKey )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the entry id is empty" } );
                if ( inoutMap.find( key ) != inoutMap.end() )
                    return unexpected( Error{ ErrorKind::AlreadyExists, "the entry id is defined twice", pKeyText != nullptr ? pKeyText : "" } );
                inoutMap.insert_or_assign( key, value );
                return {};
            }

            /** @brief 읽은 정의를 더한 결과를 검사 문맥에 적습니다(`GameDataXML::addUnique` 와 같은 오류). 더했으면 true 입니다. */
            [[nodiscard]] static bool reportAdded( const expected<void>& added, ValidationContext& context )
            {
                if ( added.has_value() )
                    return true;
                GameDataXML::reportAddFailed( context, added.error() );
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AbilityClassRegistry::AbilityClassRegistry()
        : _abilityFactories{ "AbilityClassRegistry.Ability", RegistrationOrder::Insertion, true, TextCase::IgnoreCase }
        , _attributeSetFactories{ "AbilityClassRegistry.AttributeSet", RegistrationOrder::Insertion, true, TextCase::IgnoreCase }
    {
        // 빈 표의 첫 이름들이라 겹치지 않는다 — 겹치면 레지스트리가 오류로 알린다.
        (void)_attributeSetFactories.addOwnedLogged( make_unique<AttributeSetFactoryFunc>( &AbilityClassRegistry::createDefault<AttributeSet, AttributeSet> ), "Attribute set class", "Generic" );
        (void)_attributeSetFactories.addOwnedLogged( make_unique<AttributeSetFactoryFunc>( &AbilityClassRegistry::createDefault<AttributeSet, CombatAttributeSet> ), "Attribute set class", "Combat" );
        (void)_abilityFactories.addOwnedLogged( make_unique<AbilityFactoryFunc>( &AbilityClassRegistry::createDefault<Ability, ApplyEffectsAbility> ), "Ability class", "ApplyEffects" );
    }

    AbilityClassRegistry::~AbilityClassRegistry() = default;

    Subscription AbilityClassRegistry::registerAbilityClass( const hashed_string& className, AbilityFactoryFunc factory )
    {
        SW_ASSERT( factory != nullptr );
        return _abilityFactories.addOwnedSubscribed( make_unique<AbilityFactoryFunc>( factory ), "Ability class", className.view() );
    }

    Subscription AbilityClassRegistry::registerAttributeSetClass( const hashed_string& className, AttributeSetFactoryFunc factory )
    {
        SW_ASSERT( factory != nullptr );
        return _attributeSetFactories.addOwnedSubscribed( make_unique<AttributeSetFactoryFunc>( factory ), "Attribute set class", className.view() );
    }

    unique_ptr<Ability> AbilityClassRegistry::createAbility( const AbilityCatalog& catalog, const hashed_string& abilityID ) const
    {
        const AbilityDef* pDef = catalog.findAbility( abilityID );
        if ( pDef == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilityCatalog.CreateAbilityNoAbilityCatalog", "createAbility: no ability '%#' in the catalog", abilityID.c_str() );
            return nullptr;
        }
        const AbilityFactoryFunc* const pFactory = _abilityFactories.findByName( pDef->_className.view() );
        if ( pFactory == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilityCatalog.CreateAbilityAbilityUsesClass", "createAbility: ability '%#' uses class '%#' which is not registered (registerAbilityClass)", abilityID.c_str(),
                               pDef->_className.c_str() );
            return nullptr;
        }
        unique_ptr<Ability> pAbility = ( *pFactory )();
        if ( pAbility != nullptr )
            pAbility->setDef( *pDef );
        return pAbility;
    }

    unique_ptr<AttributeSet> AbilityClassRegistry::createAttributeSet( const hashed_string& className ) const
    {
        const AttributeSetFactoryFunc* const pFactory = _attributeSetFactories.findByName( className.view() );
        if ( pFactory == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilityCatalog.CreateAttributeSetAttributeSetClass", "createAttributeSet: attribute set class '%#' is not registered (registerAttributeSetClass)", className.c_str() );
            return nullptr;
        }
        return ( *pFactory )();
    }

    bool AbilityClassRegistry::hasAbilityClass( const hashed_string& className ) const
    {
        return _abilityFactories.findByName( className.view() ) != nullptr;
    }
} // namespace sw

namespace sw
{
    AbilityCatalog::AbilityCatalog()
        : _mapEffect{}
        , _mapAbility{}
        , _mapAbilitySet{}
        , _mapCue{}
        , _mapExecutionFactory{}
    {
        registerExecutionClass( "Damage", &AbilityCatalogInternal::createDamageExecution );
    }

    AbilityCatalog::~AbilityCatalog() = default;

    void AbilityCatalog::registerExecutionClass( const hashed_string& className, ExecutionFactoryFunc factory )
    {
        if ( className.empty() || factory == nullptr )
            return;
        _mapExecutionFactory.insert_or_assign( className, factory );
    }

    expected<shared_ptr<const AbilityEffectDef>> AbilityCatalog::addEffect( const AbilityEffectDef& def )
    {
        shared_ptr<const AbilityEffectDef> pDef  = make_shared<AbilityEffectDef>( def );
        const expected<void>               added = AbilityCatalogInternal::addUnique( _mapEffect, def._id, def._id.empty(), def._id.c_str(), pDef );
        if ( added.has_value() == false )
            return unexpected( added.error() );
        return pDef;
    }

    expected<void> AbilityCatalog::addAbility( const AbilityDef& def )
    {
        return AbilityCatalogInternal::addUnique( _mapAbility, def._id, def._id.empty(), def._id.c_str(), def );
    }

    expected<void> AbilityCatalog::addAbilitySet( const AbilitySetDef& def )
    {
        return AbilityCatalogInternal::addUnique( _mapAbilitySet, def._id, def._id.empty(), def._id.c_str(), def );
    }

    expected<void> AbilityCatalog::addCue( const AbilityPresentationDef& def )
    {
        return AbilityCatalogInternal::addUnique( _mapCue, def._cueTag.getID(), def._cueTag.isValid() == false, def._cueTag.getString(), def );
    }

    void AbilityCatalog::clearDefinitions()
    {
        _mapEffect.clear();
        _mapAbility.clear();
        _mapAbilitySet.clear();
        _mapCue.clear();
    }

    const AbilityPresentationDef* AbilityCatalog::findCue( TagID cueTag ) const
    {
        if ( cueTag.isValid() == false || _mapCue.empty() )
            return nullptr;
        // 같은 태그부터 조상 쪽으로 찾는다("AbilityPresentation.Hit.Fire", "AbilityPresentation.Hit", "AbilityPresentation").
        for ( TagID tag = cueTag; tag.isValid(); tag = TagRegistry::getParent( tag ) )
        {
            const auto mapIter = _mapCue.find( tag.getID() );
            if ( mapIter != _mapCue.end() )
                return &mapIter->second;
        }
        return nullptr;
    }

    shared_ptr<const AbilityEffectDef> AbilityCatalog::findEffect( const hashed_string& effectID ) const
    {
        const auto mapIter = _mapEffect.find( effectID );
        return mapIter != _mapEffect.end() ? mapIter->second : nullptr;
    }

    const AbilityDef* AbilityCatalog::findAbility( const hashed_string& abilityID ) const
    {
        const auto mapIter = _mapAbility.find( abilityID );
        return mapIter != _mapAbility.end() ? &mapIter->second : nullptr;
    }

    const AbilitySetDef* AbilityCatalog::findAbilitySet( const hashed_string& setID ) const
    {
        const auto mapIter = _mapAbilitySet.find( setID );
        return mapIter != _mapAbilitySet.end() ? &mapIter->second : nullptr;
    }

    bool AbilityCatalog::hasAttribute( const hashed_string& attribute ) const
    {
        for ( const auto& setPair : _mapAbilitySet )
        {
            for ( const AbilitySetAttributeSetEntry& attributeSet : setPair.second._listAttributeSet )
            {
                for ( const AbilitySetAttributeEntry& entry : attributeSet._listAttribute )
                {
                    if ( entry._attribute == attribute )
                        return true;
                }
            }
        }
        return false;
    }

    XMLElementReadResult AbilityCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 어빌리티가 비용 이펙트와 쿨다운 이펙트를 참조하므로, 파일 안의 순서와 상관없이 이펙트를 먼저 모두 읽는다.
        using Element                          = XMLCatalogElement<AbilityCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&AbilityCatalog::loadEffect>( "AbilityEffect" ),
            Element::of<&AbilityCatalog::loadAbility>( "Ability" ),
            Element::of<&AbilityCatalog::loadAbilitySet>( "AbilitySet" ),
            Element::of<&AbilityCatalog::loadCue>( "AbilityPresentation" ),
        };
        return XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement );
    }

    bool AbilityCatalog::loadEffect( const XMLNode& node, ValidationContext& context )
    {
        AbilityEffectDef def;
        if ( readEffect( node, context, def ) == false )
            return false;
        const expected<shared_ptr<const AbilityEffectDef>> added = addEffect( def );
        if ( added.has_value() )
            return true;
        GameDataXML::reportAddFailed( context, added.error() );
        return false;
    }

    bool AbilityCatalog::loadAbility( const XMLNode& node, ValidationContext& context )
    {
        AbilityDef def;
        if ( readAbility( node, context, def ) == false )
            return false;
        return AbilityCatalogInternal::reportAdded( addAbility( def ), context );
    }

    bool AbilityCatalog::loadAbilitySet( const XMLNode& node, ValidationContext& context )
    {
        AbilitySetDef def;
        if ( readAbilitySet( node, context, def ) == false )
            return false;
        return AbilityCatalogInternal::reportAdded( addAbilitySet( def ), context );
    }

    bool AbilityCatalog::loadCue( const XMLNode& node, ValidationContext& context )
    {
        AbilityPresentationDef def;
        if ( readCue( node, context, def ) == false )
            return false;
        return AbilityCatalogInternal::reportAdded( addCue( def ), context );
    }

    bool AbilityCatalog::readEffect( const XMLNode& node, ValidationContext& context, AbilityEffectDef& outDef ) const
    {
        // 칸 · 열거 이름 · 범위(주기 >= 0 · 겹침 상한 >= 1)는 AbilityEffectParams 의 PROPERTY 가 본다. 깨진 칸은 그 이펙트를 넣지 않는 오류다(자르지 않는다).
        auto [params, bParamsRead] = XMLFields::readProperties<AbilityEffectParams>( node, context );
        if ( bParamsRead == false )
        {
            context.addError( "AbilityCatalog.EffectInvalidFieldsSkipped", "<AbilityEffect id=\"%#\"> has invalid fields - skipped", params._id.c_str() );
            return false;
        }
        const utf8* const pID                 = params._id.c_str();
        outDef._id                            = params._id;
        outDef._durationPolicy                = params._durationPolicy;
        outDef._durationSeconds._baseValue    = params._durationSeconds.toSecondsFloat32();
        outDef._durationSeconds._perLevel     = params._secondsPerLevel;
        outDef._periodSeconds                 = params._periodSeconds.value_or( AbilityEffectDef{}._periodSeconds );
        outDef._bExecutePeriodicOnApplication = params._bExecuteOnApplication ? SW_TRUE : SW_FALSE;
        outDef._bRefreshDurationOnStack       = params._bRefreshOnStack ? SW_TRUE : SW_FALSE;
        outDef._stackLimit                    = params._stackLimit;
        outDef._stackingPolicy                = params._stacking;
        outDef._stackExpirationPolicy         = params._stackExpiration;

        // 주기를 적었으면 0 보다 커야 한다 — 0 은 "주기 없음" 과 구별되지 않아 적은 사람의 뜻(도트 · 리젠)이 조용히 사라지거나 매 프레임 돈다(감사 G-8).
        // 주기는 지속 이펙트에만 뜻이 있다(GAS `Period` 도 Instant 에는 쓰이지 않는다).
        if ( params._periodSeconds.has_value() && ( *params._periodSeconds <= Duration::zero() || outDef._durationPolicy == EffectDurationPolicy::Instant ) )
        {
            context.addError( "AbilityCatalog.EffectPeriodInvalid", "effect '%#' has period %# - a period must be positive and the effect must not be Instant", pID, params._periodSeconds->toSeconds() );
            return false;
        }
        const bool bDurationWithoutLength = outDef._durationPolicy == EffectDurationPolicy::HasDuration && outDef._durationSeconds._baseValue <= 0.0f;
        if ( bDurationWithoutLength )
            context.addWarning( "AbilityCatalog.EffectHasDurationButSeconds", "effect '%#' is HasDuration but 'seconds' is not positive - it expires on the next update", pID );

        for ( XMLNode modifierNode = node.findChild( "Modifier" ); modifierNode; modifierNode = modifierNode.findNextSibling( "Modifier" ) )
        {
            AbilityEffectModifier modifier;
            if ( AbilityCatalogInternal::readModifier( modifierNode, pID, context, modifier ) )
                outDef._listModifier.push_back( modifier );
        }

        for ( XMLNode executionNode = node.findChild( "Execution" ); executionNode; executionNode = executionNode.findNextSibling( "Execution" ) )
        {
            const hashed_string className( executionNode.getAttributeText( "class" ) ); // 인자는 실행 클래스가 읽는다(클래스 이름 필수)
            if ( className.empty() )
            {
                context.addError( "AbilityCatalog.EffectExecutionWithoutClass", "effect '%#' has an <Execution> without a class - skipped", pID );
                return false;
            }
            const auto factoryIter = _mapExecutionFactory.find( className );
            if ( factoryIter == _mapExecutionFactory.end() )
            {
                context.addWarning( "AbilityCatalog.EffectUsesExecutionClass", "effect '%#' uses execution class '%#' which is not registered - skipped", pID, className.c_str() );
                continue;
            }
            shared_ptr<const IGameplayEffectExecution> pExecution = factoryIter->second( executionNode );
            if ( pExecution == nullptr )
            {
                context.addError( "AbilityCatalog.EffectExecutionClassInvalid", "effect '%#' has an <Execution class=\"%#\"> with invalid parameters - skipped", pID, className.c_str() );
                return false;
            }
            outDef._listExecution.push_back( std::move( pExecution ) );
        }

        return AbilityCatalogInternal::readEffectTagsAndGrants( node, pID, context, outDef );
    }

    bool AbilityCatalog::readCue( const XMLNode& node, ValidationContext& context, AbilityPresentationDef& outDef )
    {
        auto [params, bParamsRead] = XMLFields::readProperties<AbilityPresentationParams>( node, context );
        if ( bParamsRead == false )
        {
            context.addError( "AbilityCatalog.GameplayCueInvalidParams", "<AbilityPresentation tag=\"%#\"> has invalid fields - skipped", params._tag );
            return false;
        }
        const utf8* const     pTag   = params._tag.c_str();
        const optional<TagID> cueTag = TagRegistry::find( params._tag );
        if ( cueTag.has_value() == false )
        {
            context.addError( "AbilityCatalog.TagUndeclared", "<AbilityPresentation tag=\"%#\"> is not declared in the tag tables (<pack>/data/tags.xml) - skipped", pTag );
            return false;
        }
        outDef._cueTag       = *cueTag;
        outDef._prefab       = params._prefab.key(); // 둘 중 하나는 아래에서 필수로 확인한다
        outDef._soundEvent   = params._sound;
        outDef._offset       = params._offset;
        outDef._bOnRemoved   = params._bOnRemoved ? SW_TRUE : SW_FALSE;
        outDef._bPositional  = params._bPositional ? SW_TRUE : SW_FALSE;
        outDef._shake        = params._shake;
        outDef._shakeSeconds = params._shakeSeconds;
        outDef._shakeRadius  = params._shakeRadius;
        // 보여 줄 것이 없는 정의는 적은 사람의 실수다 — 조용히 아무것도 하지 않는 큐로 두지 않는다.
        if ( outDef._prefab.empty() && outDef._soundEvent.empty() && outDef._shake <= 0.0f )
        {
            context.addError( "AbilityCatalog.GameplayCueNeitherPrefab", "gameplay cue '%#' has neither prefab, sound nor shake - skipped", pTag );
            return false;
        }
        if ( outDef._shake > 0.0f && outDef._shakeSeconds <= Duration::zero() )
        {
            context.addError( "AbilityCatalog.GameplayCueShakeWithoutTime", "gameplay cue '%#' shakes the camera without shakeSeconds - skipped", pTag );
            return false;
        }
        return true;
    }

    bool AbilityCatalog::readAbility( const XMLNode& node, ValidationContext& context, AbilityDef& outDef ) const
    {
        auto [params, bParamsRead] = XMLFields::readProperties<AbilityParams>( node, context ); // id · 클래스 필수
        if ( bParamsRead == false )
        {
            context.addWarning( "AbilityCatalog.AbilityInvalidHeadSkipped", "<Ability id=\"%#\"> has an invalid head (id, class) - skipped", params._id.c_str() );
            return false;
        }
        const utf8* const pID = params._id.c_str();
        outDef._id            = params._id;
        outDef._className     = params._class;
        // 클래스 이름은 여기서 찾지 않는다. 클래스는 게임 모듈이 등록하므로 데이터를 읽는 순서에 영향받으면 안 된다. 없는 클래스는 만들 때(`createAbility`) 경고한다.

        outDef._pCostEffect                = resolveEffectReference( params._cost.empty() ? nullptr : params._cost.c_str(), pID, context.getSourceLabel() );
        outDef._pCooldownEffect            = resolveEffectReference( params._cooldown.empty() ? nullptr : params._cooldown.c_str(), pID, context.getSourceLabel() );
        outDef._bRetriggerInstancedAbility = params._bRetrigger ? SW_TRUE : SW_FALSE;
        outDef._bActivateOnGranted         = params._bActivateOnGranted ? SW_TRUE : SW_FALSE;
        bool bValid                        = true;

        // 쿨다운은 이펙트의 부여 태그로 "쿨다운 중" 을 본다(`Ability::isOnCooldown`) — 태그가 없거나 즉시 이펙트면 늘 거짓이라 조용히 연타가 된다(감사 G-8).
        // 언리얼 GAS 도 쿨다운 이펙트의 GrantedTags 로 본다(`UGameplayAbility::GetCooldownTags`). 쿠커도 이 읽기를 돌아 같은 데이터를 거절한다.
        const AbilityEffectDef* const pCooldown = outDef._pCooldownEffect.get();
        if ( pCooldown != nullptr && ( pCooldown->_grantedTags.getTagCount() == 0 || pCooldown->_durationPolicy == EffectDurationPolicy::Instant ) )
        {
            context.addError( "AbilityCatalog.CooldownEffectGrantsNoTag", "ability '%#' has cooldown effect '%#' that grants no tag or is Instant - the ability would never be on cooldown",
                              pID, pCooldown->_id.c_str() );
            bValid = false;
        }

        AbilityCatalogInternal::readTagChildren( node, "AbilityTag", outDef._abilityTags, context );
        AbilityCatalogInternal::readTagChildren( node, "CancelTag", outDef._cancelAbilitiesWithTags, context );
        AbilityCatalogInternal::readTagChildren( node, "BlockTag", outDef._blockAbilitiesWithTags, context );
        AbilityCatalogInternal::readTagChildren( node, "OwnedTag", outDef._activationOwnedTags, context );
        AbilityCatalogInternal::readTagChildren( node, "RequiredTag", outDef._activationRequiredTags, context );
        AbilityCatalogInternal::readTagChildren( node, "BlockedTag", outDef._activationBlockedTags, context );
        AbilityCatalogInternal::readTagChildren( node, "TriggerTag", outDef._triggerEventTags, context );
        AbilityCatalogInternal::readTagChildren( node, "OwnedTagTrigger", outDef._ownedTagTriggerTags, context );

        for ( XMLNode paramNode = node.findChild( "Param" ); paramNode; paramNode = paramNode.findNextSibling( "Param" ) )
        {
            auto [param, bParamRead] = XMLFields::readProperties<AbilityParamEntryParams>( paramNode, context );
            if ( bParamRead == false )
            {
                bValid = false; // 이름 없는 · 깨진 매개변수를 조용히 건너뛰지 않는다
                continue;
            }
            if ( param._text.has_value() )
            {
                outDef._mapNameParameter.insert_or_assign( param._name, *param._text );
                continue;
            }
            // 글이 아닌 매개변수는 값을 반드시 적는다 — 빠진 값을 0 으로 두지 않는다.
            if ( param._value.has_value() )
            {
                outDef._mapParameter.insert_or_assign( param._name, *param._value );
                continue;
            }
            context.addError( "AbilityCatalog.AbilityParamNeedsValue", "ability '%#' <Param name=\"%#\"> needs text or value", pID, param._name.c_str() );
            bValid = false;
        }
        if ( bValid == false )
            context.addError( "AbilityCatalog.AbilityInvalidFieldsSkipped", "ability '%#' has invalid fields - skipped", pID );
        return bValid;
    }

    bool AbilityCatalog::readAbilitySet( const XMLNode& node, ValidationContext& context, AbilitySetDef& outDef ) const
    {
        auto [head, bHeadRead] = XMLFields::readProperties<AbilityIDParams>( node, context );
        if ( bHeadRead == false )
        {
            context.addWarning( "AbilityCatalog.AbilitySetWithoutIdSkipped", "<AbilitySet> without an id - skipped" );
            return false;
        }
        const utf8* const pID = head._id.c_str();
        outDef._id            = head._id;

        for ( XMLNode setNode = node.findChild( "AttributeSet" ); setNode; setNode = setNode.findNextSibling( "AttributeSet" ) )
        {
            AbilitySetAttributeSetEntry setEntry;
            auto [setProperties, bSetRead] = XMLFields::readProperties<AbilityClassParams>( setNode, context );
            setEntry._className            = setProperties._class;
            if ( bSetRead == false )
            {
                context.addError( "AbilityCatalog.AbilitySetAttributeSetWithout", "ability set '%#' has an <AttributeSet> without a class - skipped", pID );
                return false;
            }

            for ( XMLNode attributeNode = setNode.findChild( "Attribute" ); attributeNode; attributeNode = attributeNode.findNextSibling( "Attribute" ) )
            {
                // 범위는 적은 쪽만 막는다 — 적지 않은 쪽은 빈 값이라 "제한 없음" 이다.
                auto [attributeEntry, bAttributeEntryRead] = XMLFields::readProperties<AbilitySetAttributeEntry>( attributeNode, context );
                if ( bAttributeEntryRead == false )
                {
                    context.addError( "AbilityCatalog.AbilitySetAttributeInvalid", "ability set '%#' has an <Attribute> with invalid fields - skipped", pID );
                    return false;
                }
                setEntry._listAttribute.push_back( attributeEntry );
            }
            outDef._listAttributeSet.push_back( std::move( setEntry ) );
        }

        for ( XMLNode abilityNode = node.findChild( "Ability" ); abilityNode; abilityNode = abilityNode.findNextSibling( "Ability" ) )
        {
            auto [abilityEntry, bAbilityEntryRead] = XMLFields::readProperties<AbilitySetAbilityEntry>( abilityNode, context ); // id 필수 · 레벨 >= 1 · 입력 >= -1
            if ( bAbilityEntryRead == false )
            {
                context.addError( "AbilityCatalog.AbilitySetGrantsAbility", "ability set '%#' has an <Ability> with invalid fields - skipped", pID );
                return false;
            }
            outDef._listAbility.push_back( abilityEntry );
        }

        for ( XMLNode effectNode = node.findChild( "Effect" ); effectNode; effectNode = effectNode.findNextSibling( "Effect" ) )
        {
            auto [effectEntry, bEffectEntryRead] = XMLFields::readProperties<AbilitySetEffectEntry>( effectNode, context ); // id 필수 · 레벨 >= 1
            if ( bEffectEntryRead == false )
            {
                context.addError( "AbilityCatalog.AbilitySetAppliesEffect", "ability set '%#' has an <Effect> with invalid fields - skipped", pID );
                return false;
            }
            outDef._listEffect.push_back( effectEntry );
        }

        AbilityCatalogInternal::readTagChildren( node, "Tag", outDef._looseTags, context );
        return true;
    }

    shared_ptr<const AbilityEffectDef> AbilityCatalog::resolveEffectReference( const utf8* pEffectID, const utf8* pOwnerID, string_view sourceName ) const
    {
        if ( StringUtil::isNullOrEmpty( pEffectID ) )
            return nullptr;
        // 없는 이펙트는 참조 표(`engine/settings/datacatalogreferences.xml` 의 AbilityCatalog 줄)가 오류로 알리고 로드를 멈춘다 — 여기서 따로 알리지 않는다.
        (void)pOwnerID;
        (void)sourceName;
        return findEffect( hashed_string( pEffectID ) );
    }
} // namespace sw

namespace sw
{
    /** @brief `AbilityCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Abilities, AbilityCatalog, SW_GAME_API, AbilityCatalog::kAssetType.withLoader( AssetTypeLoader::of<AbilityCatalog>( MemoryTag::Game ) ) );
} // namespace sw
