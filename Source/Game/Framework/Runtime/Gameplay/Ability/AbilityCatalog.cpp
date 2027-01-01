#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/DeclaredNameRegistry.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Gameplay/Behavior/AttributeName.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCueItemDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /** @brief 이펙트의 모디파이어(`<Modifier …/>`) 칸입니다. `backing` 은 AttributeBased, `name` 은 SetByCaller 에서 필수다(읽기가 본다). */
    REFLECT()
    struct AbilityModifierParams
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
        PROPERTY( Name = "table" )
        vector<float32> _listTableValue{}; ///< 레벨 1 부터의 값 목록(`"0,20,45"`). 적으면 `magnitude` · `perLevel` 대신 쓴다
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

    /** @brief 실행 계산(`<Execution class …>`)의 칸입니다. `class` 밖의 속성은 그 클래스의 인자이고 클래스가 제 형식으로 읽는다. */
    REFLECT()
    struct AbilityExecutionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _class{};
        PROPERTY()
        ExtraAttributeList<NamedText> _listArgument{};
    };

    /** @brief 끝 효과 줄(`<OnEnd id reason when/>`)의 칸입니다. `reason` 은 적어야 한다 — 만료와 제거를 조용히 고르지 않는다. */
    REFLECT()
    struct AbilityEndEffectParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        EffectEndReason _reason{ EffectEndReason::Expired };
        PROPERTY()
        string _when{};
    };

    /** @brief `<AbilityEffect>` 의 칸입니다. 머리 속성에 자식 원소 줄을 더합니다. */
    REFLECT()
    struct AbilityEffectFileParams : public AbilityEffectParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Modifier" )
        vector<AbilityModifierParams> _listModifier{};
        PROPERTY( XMLForm = Repeated, Name = "Execution" )
        vector<AbilityExecutionParams> _listExecution{};
        PROPERTY( XMLForm = Repeated, Name = "AssetTag" )
        vector<AbilityTagParams> _listAssetTag{};
        PROPERTY( XMLForm = Repeated, Name = "GrantedTag" )
        vector<AbilityTagParams> _listGrantedTag{};
        PROPERTY( XMLForm = Repeated, Name = "RequiredTag" )
        vector<AbilityTagParams> _listRequiredTag{};
        PROPERTY( XMLForm = Repeated, Name = "BlockedTag" )
        vector<AbilityTagParams> _listBlockedTag{};
        PROPERTY( XMLForm = Repeated, Name = "RemoveEffectsWithTag" )
        vector<AbilityTagParams> _listRemoveTag{};
        PROPERTY( XMLForm = Repeated, Name = "Cue" )
        vector<AbilityTagParams> _listCue{};
        PROPERTY( XMLForm = Repeated, Name = "OngoingRequiredTag" )
        vector<AbilityTagParams> _listOngoingRequiredTag{};
        PROPERTY( XMLForm = Repeated, Name = "GrantAbility" )
        vector<AbilityIDParams> _listGrant{};
        PROPERTY( XMLForm = Repeated, Name = "OnEnd" )
        vector<AbilityEndEffectParams> _listEndEffect{};
    };

    /** @brief `<Ability>` 의 칸입니다. 머리 속성에 태그 줄과 `<Param>` 줄을 더합니다. */
    REFLECT()
    struct AbilityFileParams : public AbilityParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "AbilityTag" )
        vector<AbilityTagParams> _listAbilityTag{};
        PROPERTY( XMLForm = Repeated, Name = "CancelTag" )
        vector<AbilityTagParams> _listCancelTag{};
        PROPERTY( XMLForm = Repeated, Name = "BlockTag" )
        vector<AbilityTagParams> _listBlockTag{};
        PROPERTY( XMLForm = Repeated, Name = "OwnedTag" )
        vector<AbilityTagParams> _listOwnedTag{};
        PROPERTY( XMLForm = Repeated, Name = "RequiredTag" )
        vector<AbilityTagParams> _listRequiredTag{};
        PROPERTY( XMLForm = Repeated, Name = "BlockedTag" )
        vector<AbilityTagParams> _listBlockedTag{};
        PROPERTY( XMLForm = Repeated, Name = "TriggerTag" )
        vector<AbilityTagParams> _listTriggerTag{};
        PROPERTY( XMLForm = Repeated, Name = "OwnedTagTrigger" )
        vector<AbilityTagParams> _listOwnedTagTrigger{};
        PROPERTY( XMLForm = Repeated, Name = "Param" )
        vector<AbilityParamEntryParams> _listParam{};
    };

    /** @brief `<AbilitySet>` 의 칸입니다. */
    REFLECT()
    struct AbilitySetFileParams : public AbilityIDParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "AttributeSet" )
        vector<AbilitySetAttributeSetEntry> _listAttributeSet{};
        PROPERTY( XMLForm = Repeated, Name = "Ability" )
        vector<AbilitySetAbilityEntry> _listAbility{};
        PROPERTY( XMLForm = Repeated, Name = "Effect" )
        vector<AbilitySetEffectEntry> _listEffect{};
        PROPERTY( XMLForm = Repeated, Name = "Tag" )
        vector<AbilityTagParams> _listTag{};
    };

    /** @brief `<AbilityCue>` 의 칸입니다. 태그에 항목 줄을 더합니다. */
    REFLECT()
    struct AbilityCueFileParams : public AbilityCueParams
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Item" )
        vector<AbilityCueItemParams> _listItem{};
    };

    /** @brief 피해 실행(`<Execution class="Damage" setByCaller attackPowerCoefficient base/>`)의 인자입니다. 셋 다 필수다. */
    REFLECT()
    struct DamageExecutionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _setByCaller{};
        PROPERTY( Required )
        float32 _attackPowerCoefficient{ 0.0f };
        PROPERTY( Required )
        float32 _base{ 0.0f };
    };

    namespace
    {
        struct AbilityCatalogInternal
        {
            static constexpr uint32 kMaxLevelTableCount = 256; ///< 레벨 표(`table`)의 칸 수 상한

            /** @brief `<X tag="A.B"/>` 줄 @p pList 를 컨테이너에 추가합니다. 태그 속성이 비어 있는 줄은 건너뜁니다. */
            template <typename TFile>
            static void addTags( const TFile& file, vector<AbilityTagParams> TFile::* pList, TagContainer& outTags, ValidationContext& context )
            {
                for ( const AbilityTagParams& params : file.*pList )
                {
                    if ( params._tag.empty() )
                        continue;
                    const optional<TagID> tag = TagRegistry::find( params._tag );
                    if ( tag.has_value() == false )
                    {
                        context.addError( "AbilityCatalog.TagUndeclared", "<%# tag=\"%#\"> is not declared in the tag tables (*.tags.xml)", XMLFields::getFieldAttributeName( pList ).c_str(), params._tag.c_str() );
                        continue;
                    }
                    outTags.addTag( *tag );
                }
            }

            /** @brief 조건식 @p text 를 @p outCondition 에 컴파일합니다(빈 글은 늘 참). 플래그는 모든 범위를 읽는다 — 평가가 주인을 넣는다. 틀리면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool tryCompileWhen( const string& text, const utf8* pOwnerID, ValidationContext& context, ConditionExpr& outCondition )
            {
                const expected<void> compiled = ConditionExpr::tryCompile( text, outCondition, GameFlags::makeSubjectNameResolver() );
                if ( compiled.has_value() )
                    return true;
                context.addError( "AbilityCatalog.InvalidCondition", "'%#' 의 when=\"%#\" 를 읽지 못했다: %#", pOwnerID, text.c_str(), compiled.error().detail() );
                return false;
            }

            /** @brief 이펙트의 태그 줄 · `<GrantAbility>` · `<OnEnd>` 줄을 옮기고 즉시 이펙트에 줄 동안 항목이 없는지 확인합니다. 어긋나면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool addEffectTagsAndGrants( const AbilityEffectFileParams& file, ValidationContext& context, AbilityEffectDef& outDef )
            {
                addTags( file, &AbilityEffectFileParams::_listAssetTag, outDef._assetTags, context );
                addTags( file, &AbilityEffectFileParams::_listGrantedTag, outDef._grantedTags, context );
                addTags( file, &AbilityEffectFileParams::_listRequiredTag, outDef._applicationRequiredTags, context );
                addTags( file, &AbilityEffectFileParams::_listBlockedTag, outDef._applicationBlockedTags, context );
                addTags( file, &AbilityEffectFileParams::_listRemoveTag, outDef._removeEffectsWithTags, context );
                addTags( file, &AbilityEffectFileParams::_listCue, outDef._cueTags, context );
                addTags( file, &AbilityEffectFileParams::_listOngoingRequiredTag, outDef._ongoingRequiredTags, context );
                for ( const AbilityIDParams& grant : file._listGrant )
                {
                    outDef._listGrantedAbility.push_back( grant._id );
                }
                for ( const AbilityEndEffectParams& params : file._listEndEffect )
                {
                    AbilityEndEffect endEffect;
                    endEffect._effectID = params._id;
                    endEffect._reason   = params._reason;
                    if ( tryCompileWhen( params._when, file._id.c_str(), context, endEffect._when ) == false )
                        return false;
                    outDef._listEndEffect.push_back( std::move( endEffect ) );
                }
                // 즉시 이펙트는 걸려 있지 않으므로 줄 동안도 끝도 없다 — 적은 것을 조용히 버리지 않고 오류로 둔다.
                const bool bInstantWithLasting = outDef._durationPolicy == EffectDurationPolicy::Instant &&
                                                 ( outDef._listGrantedAbility.empty() == false || outDef._ongoingRequiredTags.getTagCount() > 0 || outDef._listEndEffect.empty() == false );
                if ( bInstantWithLasting )
                {
                    context.addError( "AbilityCatalog.EffectInstantButGrantAbility", "effect '%#' is Instant but has <GrantAbility>, <OngoingRequiredTag> or <OnEnd> - skipped", file._id.c_str() );
                    return false;
                }
                return true;
            }

            /** @brief `<Modifier>` 줄 하나를 옮깁니다(칸 · 열거 이름은 `AbilityModifierParams` 의 PROPERTY 가 이미 보았다). 어긋나면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool tryMakeModifier( const AbilityModifierParams& params, const utf8* pEffectID, ValidationContext& context, AbilityEffectModifier& outModifier )
            {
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
                if ( params._listTableValue.size() > kMaxLevelTableCount )
                {
                    context.addError( "AbilityCatalog.EffectModifierInvalidTable", "이펙트 '%#' 의 '%#' 모디파이어 table 이 %# 칸이라 상한 %# 을 넘는다 - 이펙트를 건너뛴다", pEffectID, outModifier._attribute.c_str(),
                                      static_cast<uint32>( params._listTableValue.size() ), kMaxLevelTableCount );
                    return false;
                }
                outModifier._scalableMagnitude._listValue = params._listTableValue;

                // 빠진 칸 · 모르는 값은 그 모디파이어만 빼고 이펙트를 남기지 않는다 — 피해 이펙트가 조용히 아무것도 하지 않게 된다.
                const bool bUnknownFrom = params._from.empty() == false && StringUtil::equals( params._from, "Target" ) == false && StringUtil::equals( params._from, "Source" ) == false;
                if ( bUnknownFrom )
                {
                    context.addError( "AbilityCatalog.EffectModifierUnknownFrom", "이펙트 '%#' 의 '%#' 모디파이어 from=\"%#\" 는 Source · Target 이 아니다 - 이펙트를 건너뛴다", pEffectID, outModifier._attribute.c_str(),
                                      params._from.c_str() );
                    return false;
                }
                const bool bMissingBacking = outModifier._magnitudeSource == EffectMagnitudeSource::AttributeBased && outModifier._backingAttribute.empty();
                if ( bMissingBacking )
                {
                    context.addError( "AbilityCatalog.EffectAttributeBasedModifierNo", "이펙트 '%#' 의 AttributeBased 모디파이어 '%#' 에 backing 이 없다 - 이펙트를 건너뛴다", pEffectID, outModifier._attribute.c_str() );
                    return false;
                }
                const bool bMissingCallerName = outModifier._magnitudeSource == EffectMagnitudeSource::SetByCaller && outModifier._setByCallerName.empty();
                if ( bMissingCallerName )
                {
                    context.addError( "AbilityCatalog.EffectSetByCallerModifierNo", "이펙트 '%#' 의 SetByCaller 모디파이어 '%#' 에 name 이 없다 - 이펙트를 건너뛴다", pEffectID, outModifier._attribute.c_str() );
                    return false;
                }
                return true;
            }

            /** @brief `<Execution class="Damage">` 의 인자로 "Damage" 실행 계산을 만듭니다. 세 인자는 필수이고, 빠지거나 깨졌으면 오류를 남기고 nullptr 입니다. */
            static shared_ptr<const IAbilityEffectExecution> createDamageExecution( const vector<NamedText>& listArgument, ValidationContext& context )
            {
                auto [params, bRead] = XMLFields::readNamedValues<DamageExecutionParams>( "Execution", listArgument, context ); // 세 인자 모두 필수
                if ( bRead == false )
                    return nullptr;
                shared_ptr<DamageExecution> pExecution = make_shared<DamageExecution>();
                pExecution->setParameters( params._setByCaller, params._attackPowerCoefficient, params._base );
                return pExecution;
            }
        };

        SW_STATIC_REGISTRATION( AbilityExecutionEntry, Damage, "Damage", &AbilityCatalogInternal::createDamageExecution );
    } // namespace

    SW_DEFINE_REGISTRY( AbilityExecutionEntry::getEntries, LockedRegistrationList<const AbilityExecutionEntry>, RegistrationOrder::ByOrderThenName, TextCase::IgnoreCase )

    AbilityClassRegistry::AbilityClassRegistry()
        : _abilityFactories{ RegistrationOrder::Insertion, TextCase::IgnoreCase }
        , _attributeSetFactories{ RegistrationOrder::Insertion, TextCase::IgnoreCase }
    {
        // 빈 표의 첫 이름들이라 겹치지 않는다 — 겹치면 레지스트리가 오류로 알린다.
        (void)_attributeSetFactories.addOwnedLogged( make_unique<AttributeSetFactoryFunction>( &AbilityClassRegistry::createDefault<AttributeSet, AttributeSet> ), "Attribute set class", "Generic" );
        (void)_attributeSetFactories.addOwnedLogged( make_unique<AttributeSetFactoryFunction>( &AbilityClassRegistry::createDefault<AttributeSet, CombatAttributeSet> ), "Attribute set class", CombatAttributes::getAttributeSetClassName().view() );
        (void)_abilityFactories.addOwnedLogged( make_unique<AbilityFactoryFunction>( &AbilityClassRegistry::createDefault<Ability, ApplyEffectsAbility> ), "Ability class", "ApplyEffects" );
    }

    AbilityClassRegistry::~AbilityClassRegistry() = default;

    Subscription AbilityClassRegistry::registerAbilityFactory( const hashed_string& className, AbilityFactoryFunction factory )
    {
        SW_ASSERT( factory != nullptr );
        return _abilityFactories.subscribeOwned( make_unique<AbilityFactoryFunction>( factory ), "Ability class", className.view() );
    }

    Subscription AbilityClassRegistry::registerAttributeSetClass( const hashed_string& className, AttributeSetFactoryFunction factory )
    {
        SW_ASSERT( factory != nullptr );
        return _attributeSetFactories.subscribeOwned( make_unique<AttributeSetFactoryFunction>( factory ), "Attribute set class", className.view() );
    }

    unique_ptr<Ability> AbilityClassRegistry::createAbility( const AbilityCatalog& catalog, const hashed_string& abilityID ) const
    {
        const AbilityDef* pDef = catalog.findAbility( abilityID );
        if ( pDef == nullptr )
        {
            SW_LOG_WARNING_ID( "AbilityCatalog.CreateAbilityNoAbilityCatalog", "createAbility: no ability '%#' in the catalog", abilityID.c_str() );
            return nullptr;
        }
        const AbilityFactoryFunction* const pFactory = _abilityFactories.findByName( pDef->_className.view() );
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
        const AttributeSetFactoryFunction* const pFactory = _attributeSetFactories.findByName( className.view() );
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

    AbilityCatalog::AbilityCatalog()
        : _effects{}
        , _abilities{}
        , _abilitySets{}
        , _cues{}
    {
    }

    AbilityCatalog::~AbilityCatalog() = default;

    expected<shared_ptr<const AbilityEffectDef>> AbilityCatalog::addEffect( const AbilityEffectDef& def )
    {
        shared_ptr<const AbilityEffectDef> pDef  = make_shared<AbilityEffectDef>( def );
        const expected<int32>              added = _effects.tryAdd( EffectEntry{ def._id, pDef } );
        if ( added.has_value() == false )
            return unexpected( added.error() );
        return pDef;
    }

    const AbilityCueDef* AbilityCatalog::findCue( TagID cueTag ) const
    {
        if ( cueTag.isValid() == false || _cues.isEmpty() )
            return nullptr;
        // 같은 태그부터 조상 쪽으로 찾는다("AbilityCue.Hit.Fire", "AbilityCue.Hit", "AbilityCue").
        for ( TagID tag = cueTag; tag.isValid(); tag = TagRegistry::getParent( tag ) )
        {
            const AbilityCueDef* pDef = _cues.find( tag );
            if ( pDef != nullptr )
                return pDef;
        }
        return nullptr;
    }

    void AbilityCatalog::collectReferencedAssetPaths( vector<string>& inoutListPath ) const
    {
        if ( build::kWithClientCode == false )
            return;
        for ( const AbilityCueDef& cue : _cues.getAll() )
        {
            for ( const shared_ptr<const AbilityCueItemDef>& pItem : cue._listItem )
            {
                pItem->_pContent->collectAssetPaths( inoutListPath );
            }
        }
    }

    shared_ptr<const AbilityEffectDef> AbilityCatalog::findEffect( const hashed_string& effectID ) const
    {
        const EffectEntry* pEntry = _effects.find( effectID );
        return pEntry != nullptr ? pEntry->_pDef : nullptr;
    }

    const AbilityDef* AbilityCatalog::findAbility( const hashed_string& abilityID ) const
    {
        return _abilities.find( abilityID );
    }

    const AbilitySetDef* AbilityCatalog::findAbilitySet( const hashed_string& setID ) const
    {
        return _abilitySets.find( setID );
    }

    expected<int32> AbilityCatalog::addAbilitySet( const AbilitySetDef& def )
    {
        // shortcut: 선언을 빼지 않아 지운 세트의 이름도 표에 남는다(카탈로그를 다시 읽어도 그대로), 모드 팩이 세션 중에 붙었다 떨어지게 되면 이름마다 선언한 세트 수를 세어 뺀다.
        for ( const AbilitySetAttributeSetEntry& attributeSet : def._listAttributeSet )
        {
            for ( const AbilitySetAttributeEntry& entry : attributeSet._listAttribute )
            {
                // 코드로 더한 세트도 글로 읽은 세트와 같이 뒤바뀐 범위를 받지 않는다 — 받으면 줄 때 setAttributeRange 의 단언에 걸린다.
                const bool bRangeInverted = entry._minValue.has_value() && entry._maxValue.has_value() && ( *entry._minValue <= *entry._maxValue ) == false;
                if ( bRangeInverted )
                    return unexpected( Error{ Error::Type::InvalidArgument, "어트리뷰트 범위가 뒤바뀌었거나 NaN 이다(어트리뷰트)", entry._attribute.c_str() } );
                const expected<AttributeName::DeclareResult> declared = AttributeRegistry::declare( entry._attribute.view() );
                if ( declared.has_value() == false )
                    return unexpected( declared.error() );
            }
        }
        return _abilitySets.tryAdd( def );
    }

    XMLElementReadResult AbilityCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 어빌리티가 비용 이펙트와 쿨다운 이펙트를 참조하므로, 파일 안의 순서와 상관없이 이펙트를 먼저 모두 읽는다.
        using Element                          = XMLCatalogElement<AbilityCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&AbilityCatalog::loadEffect>( "AbilityEffect" ),
            Element::of<&AbilityCatalog::loadAbility>( "Ability" ),
            Element::of<&AbilityCatalog::loadAbilitySet>( "AbilitySet" ),
            Element::of<&AbilityCatalog::loadCue>( "AbilityCue" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement );
        if ( result.isClean() == false )
            return result;
        // 끝 효과는 id 로 잇는다(뒤에 적힌 것도 된다). 돌아오면 만료와 제거가 끝없이 이어진다.
        for ( const EffectEntry& effect : _effects.getAll() )
        {
            vector<hashed_string> listPath;
            if ( validateEndEffectCycle( effect._id, listPath, context ) == false )
                return XMLElementReadResult::makeFailed();
        }
        // 큐가 부르는 큐는 뒤에 적혔을 수 있어 모두 읽은 뒤 잇는다. 쿠커도 이 읽기를 돌아 없는 큐와 순환을 거절한다.
        for ( size_t index = 0; index < _cues.getCount(); ++index )
        {
            vector<TagID> listPath;
            if ( linkCue( _cues.getAt( index )._cueTag, listPath, context ) == false )
                return XMLElementReadResult::makeFailed();
        }
        return result;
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
        return GameDataXML::validateAdded( addAbility( def ), context );
    }

    bool AbilityCatalog::loadAbilitySet( const XMLNode& node, ValidationContext& context )
    {
        AbilitySetDef def;
        if ( readAbilitySet( node, context, def ) == false )
            return false;
        return GameDataXML::validateAdded( addAbilitySet( def ), context );
    }

    bool AbilityCatalog::loadCue( const XMLNode& node, ValidationContext& context )
    {
        AbilityCueDef def;
        if ( readCue( node, context, def ) == false )
            return false;
        return GameDataXML::validateAdded( addCue( def ), context );
    }

    bool AbilityCatalog::readEffect( const XMLNode& node, ValidationContext& context, AbilityEffectDef& outDef ) const
    {
        // 칸 · 열거 이름 · 범위(주기 >= 0 · 겹침 상한 >= 1)는 AbilityEffectParams 의 PROPERTY 가 본다. 깨진 칸은 그 이펙트를 넣지 않는 오류다(자르지 않는다).
        auto [params, bParamsRead] = XMLFields::readProperties<AbilityEffectFileParams>( node, context );
        if ( bParamsRead == false )
        {
            context.addError( "AbilityCatalog.EffectInvalidFieldsSkipped", "<AbilityEffect id=\"%#\"> has invalid fields - skipped", params._id.c_str() );
            return false;
        }
        const utf8* const pID                 = params._id.c_str();
        outDef._id                            = params._id;
        outDef._durationPolicy                = params._durationPolicy;
        outDef._duration._baseValue           = params._duration.toSecondsFloat32();
        outDef._duration._perLevel            = params._secondsPerLevel;
        outDef._period                        = params._period.value_or( AbilityEffectDef{}._period );
        outDef._bExecutePeriodicOnApplication = params._bExecuteOnApplication ? SW_TRUE : SW_FALSE;
        outDef._bRefreshDurationOnStack       = params._bRefreshOnStack ? SW_TRUE : SW_FALSE;
        outDef._stackLimit                    = params._stackLimit;
        outDef._stackingPolicy                = params._stacking;
        outDef._stackExpirationPolicy         = params._stackExpiration;

        // 주기를 적었으면 0 보다 커야 한다 — 0 은 "주기 없음" 과 구별되지 않아 적은 사람의 뜻(도트 · 리젠)이 조용히 사라지거나 매 프레임 돈다(감사 G-8).
        // 주기는 지속 이펙트에만 뜻이 있다(GAS `Period` 도 Instant 에는 쓰이지 않는다).
        const bool bBadPeriod = params._period.has_value() && ( *params._period <= Duration::zero() || outDef._durationPolicy == EffectDurationPolicy::Instant );
        if ( bBadPeriod )
        {
            context.addError( "AbilityCatalog.EffectPeriodInvalid", "effect '%#' has period %# - a period must be positive and the effect must not be Instant", pID, params._period->toSeconds() );
            return false;
        }
        const bool bDurationWithoutLength = outDef._durationPolicy == EffectDurationPolicy::HasDuration && outDef._duration._baseValue <= 0.0f;
        if ( bDurationWithoutLength )
            context.addWarning( "AbilityCatalog.EffectHasDurationButSeconds", "effect '%#' is HasDuration but 'seconds' is not positive - it expires on the next update", pID );

        for ( const AbilityModifierParams& modifierParams : params._listModifier )
        {
            AbilityEffectModifier modifier;
            if ( AbilityCatalogInternal::tryMakeModifier( modifierParams, pID, context, modifier ) == false )
                return false;
            outDef._listModifier.push_back( modifier );
        }

        for ( const AbilityExecutionParams& execution : params._listExecution )
        {
            const AbilityExecutionEntry* const pEntry = AbilityExecutionRegistry::find( execution._class.view() );
            if ( pEntry == nullptr )
            {
                context.addError( "AbilityCatalog.EffectUsesExecutionClass", "이펙트 '%#' 의 실행 클래스 '%#' 가 등록되지 않았다 - 이펙트를 건너뛴다", pID, execution._class.c_str() );
                return false;
            }
            shared_ptr<const IAbilityEffectExecution> pExecution = pEntry->_pCreate( execution._listArgument, context );
            if ( pExecution == nullptr )
            {
                context.addError( "AbilityCatalog.EffectExecutionClassInvalid", "effect '%#' has an <Execution class=\"%#\"> with invalid parameters - skipped", pID, execution._class.c_str() );
                return false;
            }
            outDef._listExecution.push_back( std::move( pExecution ) );
        }

        return AbilityCatalogInternal::addEffectTagsAndGrants( params, context, outDef );
    }

    bool AbilityCatalog::readCue( const XMLNode& node, ValidationContext& context, AbilityCueDef& outDef )
    {
        auto [params, bParamsRead] = XMLFields::readProperties<AbilityCueFileParams>( node, context );
        if ( bParamsRead == false )
        {
            context.addError( "AbilityCatalog.GameplayCueInvalidParams", "<AbilityCue tag=\"%#\"> has invalid fields - skipped", params._tag );
            return false;
        }
        const utf8* const     pTag   = params._tag.c_str();
        const optional<TagID> cueTag = TagRegistry::find( params._tag );
        if ( cueTag.has_value() == false )
        {
            context.addError( "AbilityCatalog.TagUndeclared", "<AbilityCue tag=\"%#\"> is not declared in the tag tables (*.tags.xml) - skipped", pTag );
            return false;
        }
        // 보여 줄 것이 없는 정의는 적은 사람의 실수다 — 조용히 아무것도 하지 않는 큐로 두지 않는다.
        if ( params._listItem.empty() )
        {
            context.addError( "AbilityCatalog.GameplayCueWithoutItem", "게임플레이 큐 '%#' 에 <Item> 이 하나도 없다", pTag );
            return false;
        }
        outDef._cueTag = *cueTag;
        for ( const AbilityCueItemParams& itemParams : params._listItem )
        {
            shared_ptr<const AbilityCueItemDef> pItem = AbilityCueItemDef::create( itemParams, context );
            if ( pItem == nullptr )
            {
                context.addError( "AbilityCatalog.GameplayCueInvalidItem", "게임플레이 큐 '%#' 의 항목 '%#' 을 읽지 못해 큐를 건너뛴다", pTag, itemParams._type.c_str() );
                return false;
            }
            outDef._listItem.push_back( std::move( pItem ) );
        }
        return true;
    }

    bool AbilityCatalog::linkCue( TagID cueTag, vector<TagID>& inoutPath, ValidationContext& context )
    {
        const AbilityCueDef* const pDef = _cues.find( cueTag );
        SW_ASSERT( pDef != nullptr );
        AbilityCueDef linked = *pDef;
        inoutPath.push_back( cueTag );
        for ( shared_ptr<const AbilityCueItemDef>& pItem : linked._listItem )
        {
            const TagID itemTag = pItem->_pContent->getLinkedCueTag();
            if ( itemTag.isValid() == false || pItem->_pLinkedCue != nullptr )
                continue;
            const AbilityCueDef* const pTarget = findCue( itemTag );
            if ( pTarget == nullptr )
            {
                context.addError( "AbilityCatalog.GameplayCueLinkMissing", "게임플레이 큐 '%#' 가 부르는 큐 '%#' 의 정의가 없다", cueTag.getString(), itemTag.getString() );
                return false;
            }
            if ( VectorUtil::contains( inoutPath, pTarget->_cueTag ) )
            {
                context.addError( "AbilityCatalog.GameplayCueCycle", "게임플레이 큐 '%#' 가 부르는 큐 '%#' 가 다시 자기로 돌아온다(순환)", cueTag.getString(), pTarget->_cueTag.getString() );
                return false;
            }
            if ( linkCue( pTarget->_cueTag, inoutPath, context ) == false )
                return false;
            // 바꾸기(`replace`)는 제자리 대입이라 `pTarget` 은 이제 이은 정의다.
            shared_ptr<AbilityCueItemDef> pLinkedItem = make_shared<AbilityCueItemDef>( *pItem );
            pLinkedItem->_pLinkedCue                  = make_shared<const AbilityCueDef>( *pTarget );
            pItem                                     = std::move( pLinkedItem );
        }
        inoutPath.pop_back();
        return _cues.replace( linked );
    }

    bool AbilityCatalog::validateEndEffectCycle( const hashed_string& effectID, vector<hashed_string>& inoutPath, ValidationContext& context ) const
    {
        const shared_ptr<const AbilityEffectDef> pDef = findEffect( effectID );
        if ( pDef == nullptr )
            return true;
        inoutPath.push_back( effectID );
        for ( const AbilityEndEffect& endEffect : pDef->_listEndEffect )
        {
            if ( VectorUtil::contains( inoutPath, endEffect._effectID ) )
            {
                context.addError( "AbilityCatalog.EffectEndCycle", "이펙트 '%#' 의 끝 효과 '%#' 가 다시 자기로 돌아온다(순환)", effectID.c_str(), endEffect._effectID.c_str() );
                return false;
            }
            if ( validateEndEffectCycle( endEffect._effectID, inoutPath, context ) == false )
                return false;
        }
        inoutPath.pop_back();
        return true;
    }

    bool AbilityCatalog::readAbility( const XMLNode& node, ValidationContext& context, AbilityDef& outDef ) const
    {
        auto [params, bParamsRead] = XMLFields::readProperties<AbilityFileParams>( node, context ); // id · 클래스 필수
        if ( bParamsRead == false )
        {
            context.addError( "AbilityCatalog.AbilityInvalidFieldsSkipped", "<Ability id=\"%#\"> has invalid fields - skipped", params._id.c_str() );
            return false;
        }
        const utf8* const pID = params._id.c_str();
        outDef._id            = params._id;
        outDef._className     = params._class;
        // 클래스 이름은 여기서 찾지 않는다. 클래스는 게임 모듈이 등록하므로 데이터를 읽는 순서에 영향받으면 안 된다. 없는 클래스는 만들 때(`createAbility`) 경고한다.

        // 없는 이펙트는 참조 표(`engine/settings/data_catalog_references.xml` 의 AbilityCatalog 줄)가 오류로 알리고 로드를 멈춘다 — 여기서 따로 알리지 않는다.
        outDef._pCostEffect                = params._cost.empty() ? nullptr : findEffect( params._cost );
        outDef._pCooldownEffect            = params._cooldown.empty() ? nullptr : findEffect( params._cooldown );
        outDef._bRetriggerInstancedAbility = params._bRetrigger ? SW_TRUE : SW_FALSE;
        outDef._bActivateOnGranted         = params._bActivateOnGranted ? SW_TRUE : SW_FALSE;
        outDef._montage                    = params._montage;
        bool bValid                        = AbilityCatalogInternal::tryCompileWhen( params._when, pID, context, outDef._when );

        // 쿨다운은 이펙트의 부여 태그로 "쿨다운 중" 을 본다(`Ability::isOnCooldown`) — 태그가 없거나 즉시 이펙트면 늘 거짓이라 조용히 연타가 된다(감사 G-8).
        // 언리얼 GAS 도 쿨다운 이펙트의 GrantedTags 로 본다(`UGameplayAbility::GetCooldownTags`). 쿠커도 이 읽기를 돌아 같은 데이터를 거절한다.
        const AbilityEffectDef* const pCooldown        = outDef._pCooldownEffect.get();
        const bool                    bCooldownInvalid = pCooldown != nullptr && ( pCooldown->_grantedTags.getTagCount() == 0 || pCooldown->_durationPolicy == EffectDurationPolicy::Instant );
        if ( bCooldownInvalid )
        {
            context.addError( "AbilityCatalog.CooldownEffectGrantsNoTag", "ability '%#' has cooldown effect '%#' that grants no tag or is Instant - the ability would never be on cooldown",
                              pID, pCooldown->_id.c_str() );
            bValid = false;
        }

        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listAbilityTag, outDef._abilityTags, context );
        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listCancelTag, outDef._cancelAbilitiesWithTags, context );
        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listBlockTag, outDef._blockAbilitiesWithTags, context );
        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listOwnedTag, outDef._activationOwnedTags, context );
        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listRequiredTag, outDef._activationRequiredTags, context );
        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listBlockedTag, outDef._activationBlockedTags, context );
        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listTriggerTag, outDef._triggerEventTags, context );
        AbilityCatalogInternal::addTags( params, &AbilityFileParams::_listOwnedTagTrigger, outDef._ownedTagTriggerTags, context );

        for ( const AbilityParamEntryParams& param : params._listParam )
        {
            if ( param._text.has_value() )
            {
                outDef._mapNameParameter.emplace( param._name, *param._text );
                continue;
            }
            // 글이 아닌 매개변수는 값을 반드시 적는다 — 빠진 값을 0 으로 두지 않는다.
            if ( param._value.has_value() )
            {
                outDef._mapParameter.emplace( param._name, *param._value );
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
        auto [params, bParamsRead] = XMLFields::readProperties<AbilitySetFileParams>( node, context ); // 줄의 id 필수 · 레벨 >= 1 · 입력 >= -1
        if ( bParamsRead == false )
        {
            context.addError( "AbilityCatalog.AbilitySetInvalidFieldsSkipped", "<AbilitySet id=\"%#\"> has invalid fields - skipped", params._id.c_str() );
            return false;
        }
        const utf8* const pID = params._id.c_str();
        outDef._id            = params._id;

        for ( const AbilitySetAttributeSetEntry& setEntry : params._listAttributeSet )
        {
            // 범위는 적은 쪽만 막는다 — 적지 않은 쪽은 빈 값이라 "제한 없음" 이다.
            for ( const AbilitySetAttributeEntry& attributeEntry : setEntry._listAttribute )
            {
                // 뒤바뀐 범위를 조용히 맞바꾸지 않는다 — 적은 사람이 어느 끝을 틀렸는지 코드가 알 수 없다.
                const bool bRangeInverted = attributeEntry._minValue.has_value() && attributeEntry._maxValue.has_value() && *attributeEntry._minValue > *attributeEntry._maxValue;
                if ( bRangeInverted )
                {
                    context.addError( "AbilityCatalog.AbilitySetAttributeRangeInverted", "어빌리티 세트 '%#' 의 어트리뷰트 '%#' 범위가 뒤바뀌었다(min %# > max %#) - 세트를 건너뛴다", pID, attributeEntry._attribute.c_str(), *attributeEntry._minValue,
                                      *attributeEntry._maxValue );
                    return false;
                }
            }
        }
        outDef._listAttributeSet = std::move( params._listAttributeSet );
        outDef._listAbility      = std::move( params._listAbility );
        outDef._listEffect       = std::move( params._listEffect );

        AbilityCatalogInternal::addTags( params, &AbilitySetFileParams::_listTag, outDef._looseTags, context );
        return true;
    }

    /** @brief `AbilityCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Abilities, AbilityCatalog, SW_GAME_API, AbilityCatalog::kAssetType.withLoader( AssetTypeLoader::of<AbilityCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "AbilityCatalog.cpp.gen.inl"
