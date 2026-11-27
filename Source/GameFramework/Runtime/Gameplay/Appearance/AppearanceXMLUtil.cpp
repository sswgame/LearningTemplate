#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Core/String/StringUtil.h"

#include "Engine/Object/Component/TagContainer.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "GameFramework/Runtime/Gameplay/Appearance/AppearancePlacement.h"

namespace sw
{
    namespace
    {
        struct AppearanceXMLUtilInternal
        {
            /**
             * @brief 벡터 속성 하나를 @p pParse 로 읽어 @p inoutValue 에 담습니다. 선택 속성(@p bRequired = false)은 없으면 값을 그대로 둡니다.
             * @details 있는데 읽히지 않거나 필수인데 없으면 @p context 에 오류를 더하고 값을 그대로 둡니다.
             */
            template <typename TVector>
            static void readVector( const XMLNode& node, const utf8* pAttribute, bool bRequired, const utf8* pShape, TVector& inoutValue, bool ( *pParse )( string_view, TVector& ),
                                    ValidationContext& context, string_view sourceName )
            {
                const utf8* pText = node.findAttribute( pAttribute );
                if ( pText == nullptr )
                {
                    if ( bRequired )
                        context.addError( "Appearance.AttributeMissing", "%#: <%#> needs %#=\"%#\"", sourceName, node.getName(), pAttribute, pShape );
                    return;
                }
                TVector parsed{};
                if ( pParse( string_view( pText ), parsed ) == false )
                {
                    context.addError( "Appearance.VectorShape", "%#: <%#> %#=\"%#\" must be numbers shaped \"%#\"", sourceName, node.getName(), pAttribute, pText, pShape );
                    return;
                }
                inoutValue = parsed;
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

    bool AppearanceXMLUtil::readProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, ValidationContext& context, string_view sourceName,
                                            std::initializer_list<string_view> listHandRead )
    {
        // 외형 문맥 하나가 여러 파일을 모으므로(글마다 파일 이름을 단다) 칸 읽기 동안만 출처 이름을 이 파일로 둔다.
        const string previousLabel = context.getSourceLabel();
        context.setSource( 0, sourceName );
        const bool bRead = XMLFields::readProperties( node, pInstance, typeInfo, context, listHandRead );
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

    void AppearanceXMLUtil::reportUnknownChild( const XMLNode& parent, const XMLNode& child, ValidationContext& context, string_view sourceName )
    {
        context.addError( "Appearance.UnknownElement", "%#: <%#> has unknown element <%#>", sourceName, parent.getName(), child.getName() );
    }

    hashed_string AppearanceXMLUtil::readRequiredName( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, string_view sourceName )
    {
        const hashed_string name = XMLReadUtil::readOptionalName( node, pAttribute, context );
        if ( name.empty() )
            context.addError( "Appearance.NameEmpty", "%#: <%#> needs a non-empty name attribute '%#'", sourceName, node.getName() != nullptr ? node.getName() : "?", pAttribute );
        return name;
    }

    void AppearanceXMLUtil::readNameList( const XMLNode& node, const utf8* pAttribute, vector<hashed_string>& outListName, ValidationContext& context )
    {
        XMLReadUtil::appendNameList( node.getAttributeText( pAttribute ), context, outListName );
    }

    void AppearanceXMLUtil::readOptionalFloat3( const XMLNode& node, const utf8* pAttribute, float3& inoutValue, ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, false, "x y z", inoutValue, &XMLReadUtil::parseFloat3, context, sourceName );
    }

    void AppearanceXMLUtil::readOptionalFloat4( const XMLNode& node, const utf8* pAttribute, float4& inoutValue, ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, false, "r g b a", inoutValue, &XMLReadUtil::parseFloat4, context, sourceName );
    }

    void AppearanceXMLUtil::readOptionalFloat( const XMLNode& node, const utf8* pAttribute, float32 minValue, float32 maxValue, float32& inoutValue, ValidationContext& context,
                                               string_view sourceName )
    {
        if ( XMLReadUtil::readOptionalNumber( node, pAttribute, context, minValue, maxValue, inoutValue ) == false )
            context.addError( "Appearance.ValueInvalid", "%#: <%#> has an invalid %#", sourceName, node.getName(), pAttribute );
    }

    void AppearanceXMLUtil::readOptionalInt( const XMLNode& node, const utf8* pAttribute, int32 minValue, int32 maxValue, int32& inoutValue, ValidationContext& context,
                                             string_view sourceName )
    {
        if ( XMLReadUtil::readOptionalNumber( node, pAttribute, context, minValue, maxValue, inoutValue ) == false )
            context.addError( "Appearance.ValueInvalid", "%#: <%#> has an invalid %#", sourceName, node.getName(), pAttribute );
    }

    void AppearanceXMLUtil::readRequiredFloat4( const XMLNode& node, const utf8* pAttribute, float4& outValue, ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, true, "r g b a", outValue, &XMLReadUtil::parseFloat4, context, sourceName );
    }

    void AppearanceXMLUtil::readRequiredShaderValue( const XMLNode& node, const utf8* pAttribute, float4& outValue, ValidationContext& context, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, true, "x [y [z [w]]]", outValue, &AppearanceXMLUtilInternal::parseShaderValue, context, sourceName );
    }

    void AppearanceXMLUtil::readPlacement( const XMLNode& node, const utf8* pSocketAttribute, AppearancePlacement& outPlacement, ValidationContext& context, string_view sourceName )
    {
        outPlacement._listSocket.clear();
        readNameList( node, pSocketAttribute, outPlacement._listSocket, context );
        outPlacement._offset = float3::Zero;
        float3 degrees       = float3::Zero;
        readOptionalFloat3( node, "offset", outPlacement._offset, context, sourceName );
        readOptionalFloat3( node, "rotation", degrees, context, sourceName );
        outPlacement._rotation = EulerAngles::fromDegrees( degrees );
    }

    void AppearanceXMLUtil::readTags( const XMLNode& node, const utf8* pAttribute, TagContainer& outTags )
    {
        StringUtil::forEachToken( node.getAttributeText( pAttribute ), XMLReadUtil::kListSeparators, [&]( string_view token )
        {
            outTags.addTag( TagID::request( token ) );
        } );
    }
} // namespace sw
