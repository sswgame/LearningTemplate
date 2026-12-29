#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Reflection/InstancedStruct.h"
#include "Engine/Data/Serialization/XML/NamedText.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeDesc.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 회로 루트(`<Gimmick stepTime>`)의 칸입니다. 적지 않은 칸은 이 선언의 기본값이다(`XMLFields::readProperties`). */
    REFLECT()
    struct GimmickRootParams
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0001, Units = s )
        float32 _stepTime{ constant::time::kDefaultFixedStepSeconds };
    };

    /** @brief `<Node>` 의 칸입니다. id · type 말고는 모두 노드 종류의 매개변수입니다. */
    REFLECT()
    struct GimmickNodeParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        hashed_string _type{};
        PROPERTY()
        ExtraAttributeList<GimmickParamDef> _listParam{};
    };

    namespace
    {
        struct GimmickDefInternal
        {
            static constexpr const utf8* kRootName = "Gimmick";
        };
    } // namespace

    void GimmickNodeDef::setParam( const hashed_string& name, string_view text )
    {
        GimmickParamDef* pParam = VectorUtil::findBy<&GimmickParamDef::_name>( _listParam, name );
        if ( pParam == nullptr )
        {
            pParam        = &_listParam.emplace_back();
            pParam->_name = name;
        }
        pParam->_text = string( text );
    }

    string GimmickDef::describeSource() const
    {
        return getSourceName().empty() ? string( "<gimmick>" ) : getSourceName();
    }

    string GimmickDef::describeNode( const GimmickNodeDef& node ) const
    {
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "%#: node '%#' (%#)", describeSource(), node._id.c_str(), node._type.c_str() );
        return text.toString();
    }

    const string* GimmickNodeDef::findParam( const hashed_string& name ) const
    {
        const GimmickParamDef* pParam = VectorUtil::findBy<&GimmickParamDef::_name>( _listParam, name );
        return pParam != nullptr ? &pParam->_text : nullptr;
    }

    void GimmickNodeDef::applyParamsText( string_view text, vector<string_view>& outListBadPair )
    {
        string unquoted;
        for ( const string_view pair : InstancedStructText::splitList( text, ';' ) )
        {
            string_view name;
            string_view value;
            if ( StringUtil::trySplitKeyValue( pair, name, value ) == false || InstancedStructText::unquote( value, unquoted ) == false )
            {
                outListBadPair.push_back( pair );
                continue;
            }
            setParam( hashed_string( name ), unquoted );
        }
    }

    bool GimmickDef::loadFromAsset( const AssetID& assetID )
    {
        // 새 회로에 읽고 판정을 통과해야 옮긴다. 진 다시 읽기가 돌던 회로 정의를 지우지 않는다(출처 이름도 함께 옮긴다).
        return StagedRead::into( *this, [&assetID]( GimmickDef& staged )
        { return XMLReadUtil::loadAssetDocument( assetID, GimmickDefInternal::kRootName, [&staged]( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
          { return staged.loadDocument( document, root, context ); } ); } );
    }

    bool GimmickDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        const string_view label = sourceName.empty() ? string_view( "<gimmick xml>" ) : sourceName;
        return StagedRead::into( *this, [&]( GimmickDef& staged )
        { return XMLReadUtil::loadDetachedDocument( xmlText, label, GimmickDefInternal::kRootName, [&staged]( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
          { return staged.loadDocument( document, root, context ); } ); } );
    }

    bool GimmickDef::loadDocument( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
    {
        _sourceName = context.getSourceLabel();
        return loadRoot( XMLCatalogRoot{ document, root }, context );
    }

    bool GimmickDef::load( const XMLNode& element, ValidationContext& context )
    {
        _sourceName = context.getSourceLabel();
        return loadRoot( XMLCatalogRoot{ element, XMLSourceText{} }, context ); // 다른 문서 안의 원소다. 그 원문을 받지 않아 줄이 없다
    }

    bool GimmickDef::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 적지 않으면 칸 선언의 기본 스텝 길이(constant::time::kDefaultFixedStepSeconds)다. 0 이하 · 깨진 값은 오류다.
        auto [rootParams, bRoot]               = root.readProperties<GimmickRootParams>( context ); // stepTime > 0 은 PROPERTY 가 본다
        _stepTime                              = bRoot ? rootParams._stepTime : _stepTime;
        using Element                          = XMLCatalogElement<GimmickDef>;
        static constexpr Element kArrElement[] = {
            Element::of<&GimmickDef::loadNode>( "Node" ).uncounted(),
            Element::of<&GimmickDef::loadWire>( "Wire" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ).isClean() && bRoot;
    }

    bool GimmickDef::loadNode( const XMLNode& element, ValidationContext& context )
    {
        auto [params, bRead] = XMLFields::readProperties<GimmickNodeParams>( element, context );
        const bool bUnnamed  = params._id.empty() || params._type.empty();
        if ( bRead == false || bUnnamed )
        {
            context.addWarning( "GimmickDef.NodeNeedsBothId", "<Node> needs both id and type" );
            return false;
        }
        addNode( params._id, params._type )._listParam = std::move( params._listParam );
        return true;
    }

    bool GimmickDef::loadWire( const XMLNode& element, ValidationContext& context )
    {
        auto [wire, bWireRead] = XMLFields::readProperties<GimmickWireDesc>( element, context ); // 컴포넌트가 저장하는 배선 줄과 같은 칸이다(`<Wire from to invert/>`)
        if ( bWireRead == false )
            return false;
        if ( addWire( wire._from, wire._to, wire._bInvert ) == false )
        {
            context.addWarning( "GimmickDef.WireNeedsNodePort", "<Wire from=\"%#\" to=\"%#\"> needs node.port on both ends", wire._from, wire._to );
            return false;
        }
        return true;
    }

    GimmickNodeDef& GimmickDef::addNode( const hashed_string& id, const hashed_string& type )
    {
        GimmickNodeDef node;
        node._id   = id;
        node._type = type;
        _listNode.push_back( node );
        return _listNode.back();
    }

    bool GimmickDef::addWire( string_view from, string_view to, bool bInvert )
    {
        GimmickWireDef wire;
        if ( splitPortReference( from, wire._fromNode, wire._fromPort ) == false || splitPortReference( to, wire._toNode, wire._toPort ) == false )
            return false;
        wire._bInvert = bInvert ? SW_TRUE : SW_FALSE;
        _listWire.push_back( wire );
        return true;
    }

    void GimmickDef::clear()
    {
        _listNode.clear();
        _listWire.clear();
        _stepTime = constant::time::kDefaultFixedStepSeconds;
    }

    bool GimmickDef::splitPortReference( string_view text, hashed_string& outNode, hashed_string& outPort )
    {
        const string_view trimmed            = StringUtil::trim( text );
        const size_t      dot                = trimmed.rfind( '.' );
        const bool        bMalformedPortPath = dot == string_view::npos || dot == 0 || dot + 1 >= trimmed.size();
        if ( bMalformedPortPath )
            return false;
        outNode = hashed_string( trimmed.substr( 0, dot ) );
        outPort = hashed_string( trimmed.substr( dot + 1 ) );
        return true;
    }

    const GimmickNodeDef* GimmickDef::findNode( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&GimmickNodeDef::_id>( _listNode, id );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<GimmickDef>::load`). 접미사(`.circuit.xml`)로 가르는 종류라 타입 있는 참조(`AssetRef`)가 가리킬 수 있다. */
    SW_MODULE_SHARED_ASSET_CACHE( GimmickDef, GimmickDef, SW_GAME_API, GimmickDef::kAssetType.withLoader( AssetTypeLoader::of<GimmickDef>( MemoryTag::Game ) ) );
} // namespace sw

#include "GimmickDef.cpp.gen.inl"
