#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/World/Object/Component/TagContainer.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePlacement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AppearanceXMLUtilInternal
        {
            // 외형 문맥 하나가 여러 파일을 모으므로 오류 글마다 파일 이름을 단다(`GameDataXML::relayIssues`). 실패는 문맥에 남아 로드가 진다.
            template <typename T>
            static void readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, T& inoutValue, ValidationContext& context, const XMLSourceText& source )
            {
                (void)GameDataXML::relayIssues( source, node, context, [&]( ValidationContext& issues )
                { return XMLReadUtil::readAttribute( node, pAttribute, requirement, issues, inoutValue ); } );
            }

            template <typename T>
            static void readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, T minValue, T maxValue, T& inoutValue,
                                              ValidationContext& context, const XMLSourceText& source )
            {
                (void)GameDataXML::relayIssues( source, node, context, [&]( ValidationContext& issues )
                { return node.readAttributeInRange( pAttribute, requirement, minValue, maxValue, inoutValue, issues ); } );
            }

            /** @brief 셰이더 파라미터 값 "x" · "x y" · "x y z" · "x y z w" 를 읽습니다. 파라미터가 스칼라인지 색인지는 읽는 때 알 수 없어 1~4 개를 받고, 모자란 성분은 0 입니다. */
            [[nodiscard]] static bool parseShaderValue( string_view text, float4& outValue )
            {
                float4  vec4{};
                float3  vec3{};
                float2  vec2{};
                float32 scalar = 0.0f;
                if ( XMLReadUtil::parseFloat4( text, vec4 ) )
                    outValue = vec4;
                else if ( XMLReadUtil::parseFloat3( text, vec3 ) )
                    outValue = float4( vec3._x, vec3._y, vec3._z, 0.0f );
                else if ( XMLReadUtil::parseFloat2( text, vec2 ) )
                    outValue = float4( vec2._x, vec2._y, 0.0f, 0.0f );
                else if ( StringUtil::parseFloat( text, scalar ) )
                    outValue = float4( scalar, 0.0f, 0.0f, 0.0f );
                else
                    return false;
                return true;
            }
        };
    } // namespace

    bool AppearanceXMLUtil::reportUnknownAttributes( const XMLNode& node, const utf8* const* ppKnownName, uint32 knownCount, ValidationContext& context, const XMLSourceText& source )
    {
        vector<const utf8*> listUnknown;
        if ( node.collectUnknownAttributes( ppKnownName, knownCount, listUnknown ) == 0 )
            return true;
        for ( const utf8* pName : listUnknown )
        {
            context.addError( "Appearance.UnknownAttribute", "%#: <%#> has unknown attribute '%#'", source._path, node.getName(), pName );
        }
        return false;
    }

    void AppearanceXMLUtil::readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, hashed_string& inoutValue, ValidationContext& context,
                                           const XMLSourceText& source )
    {
        AppearanceXMLUtilInternal::readAttribute( node, pAttribute, requirement, inoutValue, context, source );
    }

    void AppearanceXMLUtil::readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float3& inoutValue, ValidationContext& context, const XMLSourceText& source )
    {
        AppearanceXMLUtilInternal::readAttribute( node, pAttribute, requirement, inoutValue, context, source );
    }

    void AppearanceXMLUtil::readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float4& inoutValue, ValidationContext& context, const XMLSourceText& source )
    {
        AppearanceXMLUtilInternal::readAttribute( node, pAttribute, requirement, inoutValue, context, source );
    }

    void AppearanceXMLUtil::readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float32 minValue, float32 maxValue, float32& inoutValue,
                                                  ValidationContext& context, const XMLSourceText& source )
    {
        AppearanceXMLUtilInternal::readAttributeInRange( node, pAttribute, requirement, minValue, maxValue, inoutValue, context, source );
    }

    void AppearanceXMLUtil::readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, int32 minValue, int32 maxValue, int32& inoutValue,
                                                  ValidationContext& context, const XMLSourceText& source )
    {
        AppearanceXMLUtilInternal::readAttributeInRange( node, pAttribute, requirement, minValue, maxValue, inoutValue, context, source );
    }

    void AppearanceXMLUtil::readNameList( const XMLNode& node, const utf8* pAttribute, vector<hashed_string>& outListName, ValidationContext& context )
    {
        XMLReadUtil::appendNameList( node.getAttributeText( pAttribute ), context, outListName );
    }

    void AppearanceXMLUtil::readShaderValue( const XMLNode& node, const utf8* pAttribute, float4& outValue, ValidationContext& context, const XMLSourceText& source )
    {
        // 성분 수가 1~4 로 열려 있어 공용 읽기의 정확한 개수 규칙을 쓰지 못한다 — 빠짐 · 모양 오류는 공용 읽기의 알림을 그대로 쓴다.
        (void)GameDataXML::relayIssues( source, node, context, [&]( ValidationContext& issues )
        {
            const utf8* const pText = node.findAttribute( pAttribute );
            if ( pText == nullptr )
                return node.acceptMissing( "attribute", pAttribute, Requirement::Required, issues );
            if ( AppearanceXMLUtilInternal::parseShaderValue( string_view( pText ), outValue ) == false )
                return XMLReadUtil::reportShapeMismatch( node, pAttribute, string_view( pText ), "x [y [z [w]]]", issues );
            return true;
        } );
    }

    void AppearanceXMLUtil::readPlacement( const XMLNode& node, const utf8* pSocketAttribute, AppearancePlacement& outPlacement, ValidationContext& context, const XMLSourceText& source )
    {
        outPlacement._listSocket.clear();
        readNameList( node, pSocketAttribute, outPlacement._listSocket, context );
        outPlacement._offset = float3::Zero;
        float3 degrees       = float3::Zero;
        readAttribute( node, "offset", Requirement::Optional, outPlacement._offset, context, source );
        readAttribute( node, "rotation", Requirement::Optional, degrees, context, source );
        outPlacement._rotation = EulerAngles::fromDegrees( degrees );
    }

    optional<TagID> AppearanceXMLUtil::findTag( string_view name, ValidationContext& context, const XMLSourceText& source )
    {
        const optional<TagID> tag = TagRegistry::find( name );
        if ( tag.has_value() == false )
            context.addError( "Appearance.TagUndeclared", "%#: tag '%#' is not declared in the tag tables (<pack>/data/tags.xml)", source._path, name );
        return tag;
    }

    void AppearanceXMLUtil::readTags( const XMLNode& node, const utf8* pAttribute, TagContainer& outTags, ValidationContext& context, const XMLSourceText& source )
    {
        StringUtil::forEachToken( node.getAttributeText( pAttribute ), XMLReadUtil::kListSeparators, [&]( string_view token )
        {
            const optional<TagID> tag = findTag( token, context, source );
            if ( tag.has_value() )
                outTags.addTag( *tag );
        } );
    }
} // namespace sw
