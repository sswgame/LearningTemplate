#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Gimmick/GimmickDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/StagedRead.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    namespace
    {
        struct GimmickDefInternal
        {
            static constexpr const utf8* kRootName = "Gimmick";
        };
    } // namespace
} // namespace sw

namespace sw
{
    void GimmickNodeDef::setParam( const hashed_string& name, string_view text )
    {
        for ( GimmickParamDef& param : _listParam )
        {
            if ( param._name == name )
            {
                param._text = string( text );
                return;
            }
        }
        GimmickParamDef param;
        param._name = name;
        param._text = string( text );
        _listParam.push_back( param );
    }

    const string* GimmickNodeDef::findParam( const hashed_string& name ) const
    {
        for ( const GimmickParamDef& param : _listParam )
        {
            if ( param._name == name )
                return &param._text;
        }
        return nullptr;
    }

    bool GimmickDef::loadFromAsset( const AssetID& assetID )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context;
        const bool        bFound = XMLReadUtil::loadRootOrWarn( doc, assetID, GimmickDefInternal::kRootName, root, context );
        // 새 회로에 읽고 통과해야 옮긴다 — 진 다시 읽기가 돌던 회로 정의를 지우지 않는다(출처 이름도 함께 옮긴다).
        const bool bLoaded = bFound && StagedRead::into( *this, [&]( GimmickDef& staged )
        {
            staged._sourceName = context.getSourceLabel();
            return staged.loadRoot( XMLCatalogRoot{ root }, context );
        } );
        (void)context.report();
        return bLoaded;
    }

    bool GimmickDef::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument       doc;
        XMLNode           root;
        const string      label( sourceName.empty() ? string_view( "<gimmick xml>" ) : sourceName );
        ValidationContext context( label );
        const bool        bLoaded = XMLReadUtil::parseRootOrWarn( doc, xmlText, context, GimmickDefInternal::kRootName, root ) && StagedRead::into( *this, [&]( GimmickDef& staged )
               {
            staged._sourceName = label;
            return staged.loadRoot( XMLCatalogRoot{ root }, context );
        } );
        (void)context.report();
        return bLoaded;
    }

    bool GimmickDef::loadFromXML( const XMLNode& element, ValidationContext& context )
    {
        _sourceName = context.getSourceLabel();
        return loadRoot( XMLCatalogRoot{ element }, context );
    }

    bool GimmickDef::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 빈 회로에 읽는다(`loadFromAsset` · `loadFromDetachedText` 가 새 값을 넘긴다). 적지 않으면 기본 스텝 길이(constant::time::kDefaultFixedStepSeconds)다. 0 이하 · 깨진 값은 오류다.
        GimmickRootParams rootParams{ _stepTime };
        const bool        bRoot                = root.readProperties( rootParams, context ); // stepTime > 0 은 PROPERTY 가 본다
        _stepTime                              = bRoot ? rootParams._stepTime : _stepTime;
        using Element                          = XMLCatalogElement<GimmickDef>;
        static constexpr Element kArrElement[] = {
            Element::of<&GimmickDef::loadNode>( "Node" ).uncounted(),
            Element::of<&GimmickDef::loadWire>( "Wire" ).uncounted(),
        };
        return XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement ).isClean() && bRoot;
    }

    bool GimmickDef::loadNode( const XMLNode& element, ValidationContext& context )
    {
        const utf8* pID   = element.findAttribute( "id" );
        const utf8* pKind = element.findAttribute( "kind" );
        if ( pID == nullptr || pKind == nullptr )
        {
            context.addWarning( "GimmickDef.NodeNeedsBothId", "<Node> needs both id and kind" );
            return false;
        }
        GimmickNodeDef& node = addNode( hashed_string( pID ), hashed_string( pKind ) );
        for ( XMLAttribute attribute = element.getFirstAttribute(); attribute; attribute = attribute.getNext() )
        {
            const bool bReserved = attribute.isNamed( "id" ) || attribute.isNamed( "kind" );
            if ( bReserved == false )
                node.setParam( hashed_string( attribute.getName() ), string_view( attribute.getValue() ) );
        }
        return true;
    }

    bool GimmickDef::loadWire( const XMLNode& element, ValidationContext& context )
    {
        GimmickWireParams wire;
        if ( XMLFields::readProperties( element, wire, context ) == false )
            return false;
        if ( addWire( wire._from, wire._to, wire._bInvert ) == false )
        {
            context.addWarning( "GimmickDef.WireNeedsNodePort", "<Wire from=\"%#\" to=\"%#\"> needs node.port on both ends", wire._from, wire._to );
            return false;
        }
        return true;
    }

    GimmickNodeDef& GimmickDef::addNode( const hashed_string& id, const hashed_string& kind )
    {
        GimmickNodeDef node;
        node._id   = id;
        node._kind = kind;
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
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<GimmickDef>::acquire`). 접미사(`.circuit.xml`)로 가르는 종류라 타입 있는 참조(`AssetRef`)가 가리킬 수 있다. */
    SW_MODULE_SHARED_ASSET_CACHE( GimmickDef, GimmickDef, SW_GF_API, GimmickDef::kAssetType.withLoader( AssetTypeLoader::of<GimmickDef>( MemoryTag::Game ) ) );
} // namespace sw
