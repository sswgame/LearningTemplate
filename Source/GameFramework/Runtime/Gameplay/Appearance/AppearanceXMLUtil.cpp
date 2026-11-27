#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Core/String/StringUtil.h"

#include "Engine/Object/Component/TagSystem.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "GameFramework/Runtime/Gameplay/Appearance/AppearanceLoadReport.h"
#include "GameFramework/Runtime/Gameplay/Appearance/AppearancePlacement.h"

namespace sw
{
    namespace
    {
        struct AppearanceXMLUtilInternal
        {
            /**
             * @brief 벡터 속성 하나를 @p pParse 로 읽어 @p inoutValue 에 담습니다. 선택 속성(@p bRequired = false)은 없으면 값을 그대로 둡니다.
             * @details 있는데 읽히지 않거나 필수인데 없으면 @p report 에 오류를 더하고 값을 그대로 둡니다.
             */
            template <typename TVector>
            static void readVector( const XMLNode& node, const utf8* pAttribute, bool bRequired, const utf8* pShape, TVector& inoutValue, bool ( *pParse )( string_view, TVector& ),
                                    AppearanceLoadReport& report, string_view sourceName )
            {
                const utf8* pText = node.findAttribute( pAttribute );
                if ( pText == nullptr )
                {
                    if ( bRequired )
                        report.addErrorWithID( "Appearance.AttributeMissing", "%#: <%#> needs %#=\"%#\"", sourceName, node.getName(), pAttribute, pShape );
                    return;
                }
                TVector parsed{};
                if ( pParse( string_view( pText ), parsed ) == false )
                {
                    report.addErrorWithID( "Appearance.VectorShape", "%#: <%#> %#=\"%#\" must be numbers shaped \"%#\"", sourceName, node.getName(), pAttribute, pText, pShape );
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

    void AppearanceLoadReport::addMessage( const utf8* pID, string_view message )
    {
        _listError.push_back( string( message ) );
        _listErrorID.push_back( pID );
        SW_LOG_WRITE( sw::LogLevel::Warning, pID, "%#", message );
    }

    uint32 AppearanceLoadReport::countWithID( const utf8* pID ) const
    {
        uint32 count = 0;
        for ( const utf8* pErrorID : _listErrorID )
        {
            if ( StringUtil::equals( pErrorID, pID ) )
                ++count;
        }
        return count;
    }

    string AppearanceLoadReport::joined() const
    {
        string result;
        for ( const string& error : _listError )
        {
            result += "\n  ";
            result += error;
        }
        return result;
    }

    bool AppearanceXMLUtil::readProperties( const XMLNode& node, void* pInstance, const TypeInfo& typeInfo, AppearanceLoadReport& report, string_view sourceName,
                                            std::initializer_list<string_view> listHandRead )
    {
        ValidationContext issues;
        const bool        bRead = XMLFields::readProperties( node, pInstance, typeInfo, sourceName, listHandRead, nullptr, &issues );
        for ( const ValidationIssue& issue : issues.getIssues() )
        {
            report.addErrorWithID( issue._pLogID, "%#", issue._message );
        }
        return bRead;
    }

    bool AppearanceXMLUtil::reportUnknownAttributes( const XMLNode& node, const utf8* const* ppKnownName, uint32 knownCount, AppearanceLoadReport& report, string_view sourceName )
    {
        vector<const utf8*> listUnknown;
        if ( node.collectUnknownAttributes( ppKnownName, knownCount, listUnknown ) == 0 )
            return true;
        for ( const utf8* pName : listUnknown )
        {
            report.addErrorWithID( "Appearance.UnknownAttribute", "%#: <%#> has unknown attribute '%#'", sourceName, node.getName(), pName );
        }
        return false;
    }

    void AppearanceXMLUtil::reportUnknownChild( const XMLNode& parent, const XMLNode& child, AppearanceLoadReport& report, string_view sourceName )
    {
        report.addErrorWithID( "Appearance.UnknownElement", "%#: <%#> has unknown element <%#>", sourceName, parent.getName(), child.getName() );
    }

    hashed_string AppearanceXMLUtil::readRequiredName( const XMLNode& node, const utf8* pAttribute, AppearanceLoadReport& report, string_view sourceName )
    {
        const hashed_string name = XMLReadUtil::readOptionalName( node, pAttribute );
        if ( name.empty() )
            report.addErrorWithID( "Appearance.NameEmpty", "%#: <%#> needs a non-empty name attribute '%#'", sourceName, node.getName() != nullptr ? node.getName() : "?", pAttribute );
        return name;
    }

    void AppearanceXMLUtil::readNameList( const XMLNode& node, const utf8* pAttribute, vector<hashed_string>& outListName )
    {
        XMLReadUtil::appendNameList( node.getAttributeText( pAttribute ), outListName );
    }

    void AppearanceXMLUtil::readOptionalFloat3( const XMLNode& node, const utf8* pAttribute, float3& inoutValue, AppearanceLoadReport& report, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, false, "x y z", inoutValue, &XMLReadUtil::parseFloat3, report, sourceName );
    }

    void AppearanceXMLUtil::readOptionalFloat4( const XMLNode& node, const utf8* pAttribute, float4& inoutValue, AppearanceLoadReport& report, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, false, "r g b a", inoutValue, &XMLReadUtil::parseFloat4, report, sourceName );
    }

    void AppearanceXMLUtil::readOptionalFloat( const XMLNode& node, const utf8* pAttribute, float32 minValue, float32 maxValue, float32& inoutValue, AppearanceLoadReport& report,
                                               string_view sourceName )
    {
        if ( XMLReadUtil::readOptionalNumber( node, pAttribute, sourceName, minValue, maxValue, inoutValue ) == false )
            report.addErrorWithID( "Appearance.ValueInvalid", "%#: <%#> has an invalid %#", sourceName, node.getName(), pAttribute );
    }

    void AppearanceXMLUtil::readOptionalInt( const XMLNode& node, const utf8* pAttribute, int32 minValue, int32 maxValue, int32& inoutValue, AppearanceLoadReport& report,
                                             string_view sourceName )
    {
        if ( XMLReadUtil::readOptionalNumber( node, pAttribute, sourceName, minValue, maxValue, inoutValue ) == false )
            report.addErrorWithID( "Appearance.ValueInvalid", "%#: <%#> has an invalid %#", sourceName, node.getName(), pAttribute );
    }

    void AppearanceXMLUtil::readRequiredFloat4( const XMLNode& node, const utf8* pAttribute, float4& outValue, AppearanceLoadReport& report, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, true, "r g b a", outValue, &XMLReadUtil::parseFloat4, report, sourceName );
    }

    void AppearanceXMLUtil::readRequiredShaderValue( const XMLNode& node, const utf8* pAttribute, float4& outValue, AppearanceLoadReport& report, string_view sourceName )
    {
        AppearanceXMLUtilInternal::readVector( node, pAttribute, true, "x [y [z [w]]]", outValue, &AppearanceXMLUtilInternal::parseShaderValue, report, sourceName );
    }

    void AppearanceXMLUtil::readPlacement( const XMLNode& node, const utf8* pSocketAttribute, AppearancePlacement& outPlacement, AppearanceLoadReport& report, string_view sourceName )
    {
        outPlacement._listSocket.clear();
        readNameList( node, pSocketAttribute, outPlacement._listSocket );
        outPlacement._offset = float3::Zero;
        float3 degrees       = float3::Zero;
        readOptionalFloat3( node, "offset", outPlacement._offset, report, sourceName );
        readOptionalFloat3( node, "rotation", degrees, report, sourceName );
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
