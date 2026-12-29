#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementRuleCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementGrid.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 이름 하나만 받는 선언(`<Flag id/>` · `<Stimulus id>`)의 칸입니다. */
    REFLECT()
    struct ElementNameParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
    };

    /** @brief `<Material>` 의 칸입니다. id · flags 말고는 모두 이름 붙은 정수 수치입니다. */
    REFLECT()
    struct ElementMaterialParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY( Name = "flags" )
        vector<hashed_string> _listFlag{};
        PROPERTY()
        ExtraAttributeList<ElementMaterialParam> _listParam{};
    };

    /** @brief 자극 규칙(`<On …/>`)의 칸입니다. 이름은 이 표에서 앞에 선언한 것만 가리키며, 읽기가 번호로 바꾼다. */
    REFLECT()
    struct ElementStimulusRuleParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _elementMaterial{}; ///< 원소 재질 이름(이 표의 `<Material id>`) — 머티리얼 참조 칸 `material` 과 이름을 가른다
        PROPERTY()
        hashed_string _flag{};
        PROPERTY()
        hashed_string _status{};
        PROPERTY()
        hashed_string _without{};
        PROPERTY()
        hashed_string _setMaterial{};
        PROPERTY()
        hashed_string _addStatus{};
        PROPERTY()
        hashed_string _removeStatus{};
        PROPERTY()
        hashed_string _floodStatus{};
        PROPERTY()
        hashed_string _through{};
        PROPERTY()
        hashed_string _event{};
    };

    /** @brief 스텝 규칙(`<Expire>` · `<Convert>` · `<Spread>`)의 칸입니다. 이름은 읽기가 번호로 바꾼다. */
    REFLECT()
    struct ElementStepRuleParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _status{};
        PROPERTY()
        hashed_string _neighbor{};
        PROPERTY()
        hashed_string _setMaterial{};
        PROPERTY()
        hashed_string _to{};
        PROPERTY( Min = 0 )
        int32 _after{ 1 }; ///< `ElementStepRule::_after` 의 기본값과 같다
        PROPERTY()
        bool _bCrosswind{ false };
        PROPERTY()
        hashed_string _stepsParam{};
        PROPERTY()
        hashed_string _event{};
        PROPERTY()
        ElementSpreadPattern _pattern{ ElementSpreadPattern::Neighbors4 };
    };

    namespace
    {
        struct ElementRuleCatalogInternal
        {
            static constexpr const utf8* kRootName = "ElementRules";

            static bool isStepRuleElement( const utf8* pName ) { return ElementGrid::findStepRuleOps( pName ) != nullptr; }
        };

    } // namespace

    /** 격자가 옛 테이블을 가리키므로 제자리에서 바꾸지 않고 떼어 낸다. 스키마 테스트와 카탈로그 편집기도 이 정의로 파일을 읽는다. */
    SW_MODULE_SHARED_ASSET_CACHE( ElementRules, ElementRuleCatalog, SW_GAME_API,
                                  ElementRuleCatalog::kAssetType.withLoader( AssetTypeLoader::of<ElementRuleCatalog>( MemoryTag::Game ) ) );

    optional<int32> ElementMaterialDef::getParam( const hashed_string& name ) const
    {
        const ElementMaterialParam* pParam = VectorUtil::findBy<&ElementMaterialParam::_name>( _listParam, name );
        return pParam != nullptr ? optional<int32>{ pParam->_value } : nullopt;
    }

    void ElementRuleCatalog::clear()
    {
        _listFlag.clear();
        _listMaterial.clear();
        _listStatus.clear();
        _listStimulus.clear();
        _listStepRule.clear();
        _stepTime = ElementRuleRootParams::kDefaultStepTime;
    }

    optional<int32> ElementRuleCatalog::addFlag( const hashed_string& id )
    {
        optional<int32> existing = findFlag( id );
        if ( existing.has_value() )
            return existing;
        if ( static_cast<int32>( _listFlag.size() ) >= kMaxFlagCount )
            return nullopt;
        _listFlag.push_back( id );
        return static_cast<int32>( _listFlag.size() ) - 1;
    }

    optional<int32> ElementRuleCatalog::addMaterial( const hashed_string& id, const vector<hashed_string>& listFlag )
    {
        if ( findMaterial( id ).has_value() || static_cast<int32>( _listMaterial.size() ) >= kMaxMaterialCount )
            return nullopt;
        ElementMaterialDef material;
        material._id = id;
        for ( const hashed_string& flagName : listFlag )
        {
            const optional<int32> flag = findFlag( flagName );
            if ( flag.has_value() == false )
                return nullopt;
            material._flags |= 1u << static_cast<uint32>( *flag );
        }
        _listMaterial.push_back( material );
        return static_cast<int32>( _listMaterial.size() ) - 1;
    }

    optional<int32> ElementRuleCatalog::addStatus( const hashed_string& id, ElementStatusType type, int32 steps )
    {
        if ( findStatus( id ).has_value() || static_cast<int32>( _listStatus.size() ) >= kMaxStatusCount )
            return nullopt;
        ElementStatusDef status;
        status._id    = id;
        status._type  = type;
        status._steps = steps;
        _listStatus.push_back( status );
        return static_cast<int32>( _listStatus.size() ) - 1;
    }

    int32 ElementRuleCatalog::addStimulus( const hashed_string& id )
    {
        const optional<int32> existing = findStimulus( id );
        if ( existing.has_value() )
            return *existing;
        ElementStimulusDef stimulus;
        stimulus._id = id;
        _listStimulus.push_back( stimulus );
        return static_cast<int32>( _listStimulus.size() ) - 1;
    }

    void ElementRuleCatalog::addStimulusRule( int32 stimulus, const ElementStimulusRule& rule )
    {
        if ( VectorUtil::isValidIndex( _listStimulus, stimulus ) )
            _listStimulus[static_cast<size_t>( stimulus )]._listRule.push_back( rule );
    }

    void ElementRuleCatalog::addStepRule( const ElementStepRule& rule )
    {
        _listStepRule.push_back( rule );
    }

    optional<int32> ElementRuleCatalog::findFlag( const hashed_string& id ) const
    {
        return VectorUtil::findIndex<int32>( _listFlag, id );
    }

    optional<int32> ElementRuleCatalog::findMaterial( const hashed_string& id ) const
    {
        return VectorUtil::findIndexBy<&ElementMaterialDef::_id, int32>( _listMaterial, id );
    }

    optional<int32> ElementRuleCatalog::findStatus( const hashed_string& id ) const
    {
        return VectorUtil::findIndexBy<&ElementStatusDef::_id, int32>( _listStatus, id );
    }

    optional<int32> ElementRuleCatalog::findStimulus( const hashed_string& id ) const
    {
        return VectorUtil::findIndexBy<&ElementStimulusDef::_id, int32>( _listStimulus, id );
    }

    bool ElementRuleCatalog::hasFlag( int32 material, int32 flag ) const
    {
        const bool bInvalidFlagRequest = VectorUtil::isValidIndex( _listMaterial, material ) == false || flag < 0;
        if ( bInvalidFlagRequest )
            return false;
        return ( _listMaterial[static_cast<size_t>( material )]._flags & ( 1u << static_cast<uint32>( flag ) ) ) != 0;
    }

    bool ElementRuleCatalog::loadFromAsset( const AssetID& assetID )
    {
        // 새 표에 읽고 판정을 통과해야 옮긴다. 진 다시 읽기가 쓰던 표를 지우지 않는다.
        return StagedRead::into( *this, [&assetID]( ElementRuleCatalog& staged )
        {
            return XMLReadUtil::loadAssetDocument( assetID, ElementRuleCatalogInternal::kRootName, [&staged]( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
            { return staged.loadRoot( XMLCatalogRoot{ document, root }, context ); } );
        } );
    }

    bool ElementRuleCatalog::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return StagedRead::into( *this, [&]( ElementRuleCatalog& staged )
        {
            return XMLReadUtil::loadDetachedDocument( xmlText, sourceName, ElementRuleCatalogInternal::kRootName, [&staged]( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
            { return staged.loadRoot( XMLCatalogRoot{ document, root }, context ); } );
        } );
    }

    bool ElementRuleCatalog::readIndex( const hashed_string& name, const XMLNode& node, const utf8* pAttribute, optional<int32> ( ElementRuleCatalog::*pFind )( const hashed_string& ) const,
                                        optional<int32>& outIndex, ValidationContext& context ) const
    {
        outIndex.reset();
        if ( name.empty() ) // 적지 않으면 "없음"(빈 값)
            return true;
        outIndex = ( this->*pFind )( name );
        if ( outIndex.has_value() )
            return true;
        context.addWarning( "ElementRuleCatalog.NamesNothingDeclaredTable", "<%#> %#=\"%#\" names nothing declared in this table", node.getName(), pAttribute, name.c_str() );
        return false;
    }

    bool ElementRuleCatalog::readStimulusRule( const XMLNode& node, ElementStimulusRule& outRule, ValidationContext& context ) const
    {
        auto [params, bValid] = XMLFields::readProperties<ElementStimulusRuleParams>( node, context );
        bValid                = readIndex( params._elementMaterial, node, "elementMaterial", &ElementRuleCatalog::findMaterial, outRule._material, context ) && bValid;
        bValid                = readIndex( params._flag, node, "flag", &ElementRuleCatalog::findFlag, outRule._flag, context ) && bValid;
        bValid                = readIndex( params._status, node, "status", &ElementRuleCatalog::findStatus, outRule._status, context ) && bValid;
        bValid                = readIndex( params._without, node, "without", &ElementRuleCatalog::findStatus, outRule._without, context ) && bValid;
        bValid                = readIndex( params._setMaterial, node, "setMaterial", &ElementRuleCatalog::findMaterial, outRule._setMaterial, context ) && bValid;
        bValid                = readIndex( params._addStatus, node, "addStatus", &ElementRuleCatalog::findStatus, outRule._addStatus, context ) && bValid;
        bValid                = readIndex( params._removeStatus, node, "removeStatus", &ElementRuleCatalog::findStatus, outRule._removeStatus, context ) && bValid;
        bValid                = readIndex( params._floodStatus, node, "floodStatus", &ElementRuleCatalog::findStatus, outRule._floodStatus, context ) && bValid;
        bValid                = readIndex( params._through, node, "through", &ElementRuleCatalog::findFlag, outRule._floodThrough, context ) && bValid;
        outRule._event        = params._event;
        if ( outRule._floodStatus.has_value() && outRule._floodThrough.has_value() == false )
        {
            context.addWarning( "ElementRuleCatalog.FloodStatusNeedsThroughFlag", "<On floodStatus> needs through=\"<flag>\"" );
            bValid = false;
        }
        return bValid;
    }

    bool ElementRuleCatalog::loadStepRule( const XMLNode& node, ValidationContext& context )
    {
        ElementStepRule rule;
        rule._pOps = ElementGrid::findStepRuleOps( node.getName() ); // 원소 표가 있는 종류만 넘긴다
        if ( readStepRule( node, rule, context ) == false )
            return false;
        addStepRule( rule );
        return true;
    }

    bool ElementRuleCatalog::readStepRule( const XMLNode& node, ElementStepRule& outRule, ValidationContext& context ) const
    {
        auto [params, bValid] = XMLFields::readProperties<ElementStepRuleParams>( node, context ); // 상태 필수 · 형태는 ENUM() 이름 · after >= 0
        bValid                = readIndex( params._status, node, "status", &ElementRuleCatalog::findStatus, outRule._status, context ) && bValid;
        bValid                = readIndex( params._neighbor, node, "neighbor", &ElementRuleCatalog::findMaterial, outRule._material, context ) && bValid;
        bValid                = readIndex( params._setMaterial, node, "setMaterial", &ElementRuleCatalog::findMaterial, outRule._setMaterial, context ) && bValid;
        bValid                = readIndex( params._to, node, "to", &ElementRuleCatalog::findFlag, outRule._toFlag, context ) && bValid;
        outRule._after        = params._after;
        outRule._bCrosswind   = params._bCrosswind;
        outRule._stepsParam   = params._stepsParam;
        outRule._event        = params._event;
        outRule._pattern      = params._pattern;
        if ( bValid && outRule._status.has_value() == false )
        {
            context.addWarning( "ElementRuleCatalog.NeedsStatus", "<%#> needs a status", node.getName() );
            bValid = false;
        }
        return bValid;
    }

    bool ElementRuleCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 적지 않으면 칸 선언의 기본 스텝 길이(`ElementRuleRootParams::kDefaultStepTime`)다. 0 이하 · 깨진 값은 오류다.
        auto [rootParams, bRoot] = root.readProperties<ElementRuleRootParams>( context ); // stepTime > 0 은 PROPERTY 가 본다
        _stepTime                = bRoot ? rootParams._stepTime : _stepTime;
        // 이름은 앞에서 선언한 것만 가리킬 수 있다. 그래서 플래그, 상태, 재질을 먼저 모두 읽고 규칙을 읽는다.
        using Element                          = XMLCatalogElement<ElementRuleCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ElementRuleCatalog::loadFlag>( "Flag" ).uncounted(),
            Element::of<&ElementRuleCatalog::loadStatus>( "Status" ).uncounted(),
            Element::of<&ElementRuleCatalog::loadMaterial>( "Material" ).uncounted(),
            Element::of<&ElementRuleCatalog::loadStimulus>( "Stimulus" ).uncounted(),
            Element::of<&ElementRuleCatalog::loadStep>( "Step" ).uncounted(),
        };
        return XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement ).isClean() && bRoot;
    }

    bool ElementRuleCatalog::loadFlag( const XMLNode& node, ValidationContext& context )
    {
        auto [flag, bRead] = XMLFields::readProperties<ElementNameParams>( node, context );
        if ( addFlag( flag._id ).has_value() == false )
        {
            context.addWarning( "ElementRuleCatalog.MoreFlags", "more than %# flags", kMaxFlagCount );
            return false;
        }
        return bRead;
    }

    bool ElementRuleCatalog::loadStatus( const XMLNode& node, ValidationContext& context )
    {
        auto [status, bRead] = XMLFields::readProperties<ElementStatusDef>( node, context ); // 종류는 ENUM() 이름 · steps >= 1
        if ( addStatus( status._id, status._type, status._steps ).has_value() == false )
        {
            context.addWarning( "ElementRuleCatalog.DuplicateStatusMoreStatuses", "duplicate status or more than %# statuses", kMaxStatusCount );
            return false;
        }
        return bRead;
    }

    bool ElementRuleCatalog::loadMaterial( const XMLNode& child, ValidationContext& context )
    {
        auto [params, bValid]          = XMLFields::readProperties<ElementMaterialParams>( child, context );
        const optional<int32> material = addMaterial( params._id, params._listFlag );
        if ( material.has_value() == false )
        {
            context.addWarning( "ElementRuleCatalog.MaterialIdDuplicateNames", "<Material id=\"%#\"> is a duplicate or names an undeclared flag", params._id.c_str() );
            return false;
        }
        _listMaterial[static_cast<size_t>( *material )]._listParam = std::move( params._listParam );
        return bValid;
    }

    bool ElementRuleCatalog::loadStimulus( const XMLNode& child, ValidationContext& context )
    {
        bool bValid = true;

        auto [stimulusProperties, bStimulusPropertiesRead] = XMLFields::readProperties<ElementNameParams>( child, context );
        bValid                                             = bStimulusPropertiesRead && bValid;
        const int32 stimulus                               = addStimulus( stimulusProperties._id );
        for ( const XMLNode ruleNode : child.children( "On" ) )
        {
            ElementStimulusRule rule;
            bValid = readStimulusRule( ruleNode, rule, context ) && bValid;
            addStimulusRule( stimulus, rule );
        }
        return bValid;
    }

    bool ElementRuleCatalog::loadStep( const XMLNode& stepNode, ValidationContext& context )
    {
        // 규칙은 적힌 순서대로 모으고 적용한다(문서 순서).
        using Element                          = XMLCatalogElement<ElementRuleCatalog>;
        static constexpr Element kArrElement[] = {
            Element::accepting<&ElementRuleCatalog::loadStepRule>( &ElementRuleCatalogInternal::isStepRuleElement ),
        };
        return XMLElementReadResult::readChildren( *this, stepNode, context, kArrElement, XMLSourceText{} ).isClean();
    }
} // namespace sw

#include "ElementRuleCatalog.cpp.gen.inl"
