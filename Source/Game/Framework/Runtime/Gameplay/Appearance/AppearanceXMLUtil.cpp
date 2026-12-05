#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringUtil.h"

#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearancePlacement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AppearanceXMLUtilInternal
        {
            /**
             * @brief 공용 읽기 @p read 를 빈 문맥에 돌리고, 남은 오류에 파일 이름을 머리로 달아 @p context 에 옮깁니다.
             * @details 외형 문맥 하나가 여러 파일을 모으므로 글마다 파일 이름이 있어야 한다. 실패하면 값은 그대로다(공용 읽기의 규칙).
             */
            template <typename TRead>
            static void relayIssues( ValidationContext& context, string_view sourceName, TRead&& read )
            {
                ValidationContext issues;
                (void)read( issues ); // 실패는 아래 문맥 옮기기가 알린다
                for ( const ValidationIssue& issue : issues.getIssues() )
                {
                    context.addError( issue._pLogID, "%#: %#", sourceName, string_view( issue._message.c_str(), issue._message.size() ) );
                }
            }

            template <typename T>
            static void readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, T& inoutValue, ValidationContext& context, string_view sourceName )
            {
                relayIssues( context, sourceName, [&]( ValidationContext& issues )
                { return XMLReadUtil::readAttribute( node, pAttribute, requirement, issues, inoutValue ); } );
            }

            template <typename T>
            static void readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, T minValue, T maxValue, T& inoutValue,
                                              ValidationContext& context, string_view sourceName )
            {
                relayIssues( context, sourceName,
                             [&]( ValidationContext& issues )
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

    bool AppearanceXMLUtil::readAttributes( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context, string_view sourceName,
                                            std::initializer_list<string_view> listHandRead )
    {
        // 외형 문맥 하나가 여러 파일을 모으므로(글마다 파일 이름을 단다) 칸 읽기 동안만 출처 이름을 이 파일로 둔다.
        const string previousLabel = context.getSourceLabel();
        context.setSource( 0, sourceName );
        const bool bRead = XMLFields::overlayProperties( node, pInstance, typeInfo, context, listHandRead );
        context.setSource( 0, previousLabel );
        return bRead;
    }

    bool AppearanceXMLUtil::reportUnknownAttributes( const XMLNode& node, const utf8* const* ppKnownName, uint32 knownCount, ValidationContext& context, string_view sourceName )
    {
        vector<const utf8*> listUnknown;
        if ( node.collectUnknownAttributes( ppKnownName, knownCount, listUnknown ) == 0 )
            return true;
        for ( const utf8* pName : listUnknown )
        {
            context.addError( "Appearance.UnknownAttribute", "%#: <%#> has unknown attribute '%#'", sourceName, node.getName(), pName );
        }
        return false;
    }

    void AppearanceXMLUtil::readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, hashed_string& inoutValue, ValidationContext& context,
                                           string_view sourceName )
    {
        AppearanceXMLUtilInternal::readAttribute( node, pAttribute, requirement, inoutValue, context, sourceName );
    }

    void AppearanceXMLUtil::readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float3& inoutValue, ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readAttribute( node, pAttribute, requirement, inoutValue, context, sourceName );
    }

    void AppearanceXMLUtil::readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float4& inoutValue, ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readAttribute( node, pAttribute, requirement, inoutValue, context, sourceName );
    }

    void AppearanceXMLUtil::readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, float32 minValue, float32 maxValue, float32& inoutValue,
                                                  ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readAttributeInRange( node, pAttribute, requirement, minValue, maxValue, inoutValue, context, sourceName );
    }

    void AppearanceXMLUtil::readAttributeInRange( const XMLNode& node, const utf8* pAttribute, Requirement requirement, int32 minValue, int32 maxValue, int32& inoutValue,
                                                  ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readAttributeInRange( node, pAttribute, requirement, minValue, maxValue, inoutValue, context, sourceName );
    }

    void AppearanceXMLUtil::readNameList( const XMLNode& node, const utf8* pAttribute, vector<hashed_string>& outListName, ValidationContext& context )
    {
        XMLReadUtil::appendNameList( node.getAttributeText( pAttribute ), context, outListName );
    }

    void AppearanceXMLUtil::readShaderValue( const XMLNode& node, const utf8* pAttribute, float4& outValue, ValidationContext& context, string_view sourceName )
    {
        // 성분 수가 1~4 로 열려 있어 공용 읽기의 정확한 개수 규칙을 쓰지 못한다 — 빠짐 · 모양 오류 id 만 공용 읽기와 맞춘다.
        const utf8* const pText = node.findAttribute( pAttribute );
        if ( pText == nullptr )
            context.addError( "Xml.MissingRequired", "%#: <%#> has no required attribute '%#'", sourceName, node.getName(), pAttribute );
        else if ( AppearanceXMLUtilInternal::parseShaderValue( string_view( pText ), outValue ) == false )
            context.addError( "Xml.AttributeShapeMismatch", "%#: <%#> %#=\"%#\" must be numbers shaped \"x [y [z [w]]]\"", sourceName, node.getName(), pAttribute, pText );
    }

    void AppearanceXMLUtil::readPlacement( const XMLNode& node, const utf8* pSocketAttribute, AppearancePlacement& outPlacement, ValidationContext& context, string_view sourceName )
    {
        outPlacement._listSocket.clear();
        readNameList( node, pSocketAttribute, outPlacement._listSocket, context );
        outPlacement._offset = float3::Zero;
        float3 degrees       = float3::Zero;
        readAttribute( node, "offset", Requirement::Optional, outPlacement._offset, context, sourceName );
        readAttribute( node, "rotation", Requirement::Optional, degrees, context, sourceName );
        outPlacement._rotation = EulerAngles::fromDegrees( degrees );
    }

    optional<TagID> AppearanceXMLUtil::findTag( string_view name, ValidationContext& context, string_view sourceName )
    {
        const optional<TagID> tag = TagRegistry::find( name );
        if ( tag.has_value() == false )
            context.addError( "Appearance.TagUndeclared", "%#: tag '%#' is not declared in the tag tables (<pack>/data/tags.xml)", sourceName, name );
        return tag;
    }

    void AppearanceXMLUtil::readTags( const XMLNode& node, const utf8* pAttribute, TagContainer& outTags, ValidationContext& context, string_view sourceName )
    {
        StringUtil::forEachToken( node.getAttributeText( pAttribute ), XMLReadUtil::kListSeparators, [&]( string_view token )
        {
            const optional<TagID> tag = findTag( token, context, sourceName );
            if ( tag.has_value() )
                outTags.addTag( *tag );
        } );
    }
} // namespace sw
