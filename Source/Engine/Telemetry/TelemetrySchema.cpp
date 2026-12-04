#include "pch.h"

#include "Engine/Telemetry/TelemetrySchema.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetReadOrigin.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct TelemetrySchemaInternal
        {
            static constexpr const utf8* kRootName = "TelemetrySchema";

            static constexpr const utf8* kArrRootChild[]  = { "Pipeline", "Event" };
            static constexpr const utf8* kArrEventChild[] = { "Field" };
            /** @brief 필드 이름으로 쓸 수 없는 이름 — 사건 줄의 고정 키와 겹친다. */
            static constexpr const utf8* kArrReservedFieldName[] = { "type", "event", "seq", "t", "sample", "session" };

            static bool isReservedFieldName( string_view name )
            {
                for ( const utf8* pReserved : kArrReservedFieldName )
                {
                    if ( StringUtil::equals( name, pReserved, TextCase::IgnoreCase ) )
                        return true;
                }
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    TelemetryFieldDef::TelemetryFieldDef()
        : _bRequired{ SW_FALSE }
    {
    }

    const utf8* toString( TelemetryFieldKind type )
    {
        return getEnumName( type );
    }

    const TelemetryFieldDef* TelemetryEventDef::findField( const hashed_string& name ) const
    {
        return VectorUtil::findBy<&TelemetryFieldDef::_name>( _listField, name );
    }

    TelemetrySchema::TelemetrySchema()
        : _listEvent{}
        , _settings{}
        , _version{ 0 }
    {
    }

    bool TelemetrySchema::loadFromAsset( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        XMLDocument       doc;
        AssetReadOrigin   origin;
        if ( doc.loadAsset( assetID, &origin ) == false )
        {
            SW_LOG_WARNING_ID( "TelemetrySchema.FailedReadTelemetrySchema", "Failed to read telemetry schema %#", path );
            return false;
        }
        ValidationContext context( origin.toString() );
        const bool        bLoaded = loadRoot( doc.getRoot( TelemetrySchemaInternal::kRootName ), context );
        (void)context.report();
        return bLoaded;
    }

    bool TelemetrySchema::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument doc;
        if ( doc.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_WARNING_ID( "TelemetrySchema.FailedParseTelemetrySchema", "Failed to parse telemetry schema %#", sourceName );
            return false;
        }
        ValidationContext context( sourceName );
        const bool        bLoaded = loadRoot( doc.getRoot( TelemetrySchemaInternal::kRootName ), context );
        (void)context.report();
        return bLoaded;
    }

    void TelemetrySchema::clear()
    {
        _listEvent.clear();
        _settings = TelemetryPipelineSettings{};
        _version  = 0;
    }

    const TelemetryEventDef* TelemetrySchema::findEvent( const hashed_string& eventID ) const
    {
        return VectorUtil::findBy<&TelemetryEventDef::_id>( _listEvent, eventID );
    }

    bool TelemetrySchema::loadRoot( const XMLNode& root, ValidationContext& context )
    {
        using Internal = TelemetrySchemaInternal;
        // 판정은 문맥에 적고 파일을 받을지 정하는 자리에서 낸다.
        if ( root.isValid() == false )
        {
            context.addWarning( "TelemetrySchema.MissingRoot", "missing <%#> root", Internal::kRootName );
            return false;
        }
        // 파일 하나는 통째로 받거나 통째로 버린다 — 반쯤 읽힌 스키마는 어느 사건이 빠졌는지 보이지 않는다.
        auto [rootParams, bValid]           = XMLFields::readProperties<TelemetrySchemaRootParams>( root, context );
        vector<TelemetryEventDef> listEvent = _listEvent;
        TelemetryPipelineSettings settings  = _settings;
        bValid                              = root.reportUnknownChildren( Internal::kArrRootChild, context ) && bValid;
        // 적지 않은 칸은 정의 구조체의 초기값이다. 깨진 값 · 범위 밖 값은 자르지 않고 오류이며, 파일 전체를 받지 않는다(칸 · 범위는 PROPERTY 가 정본이다).
        for ( XMLNode node = root.findChild( "Pipeline" ); node; node = node.findNextSibling( "Pipeline" ) )
        {
            // 앞 파일 · 앞 `<Pipeline>` 이 정한 칸을 잇는다(덮어쓰기 읽기).
            bValid = XMLFields::overlayProperties( node, settings, context ) && node.reportUnknownChildren( nullptr, 0, context ) && bValid;
        }
        for ( XMLNode node = root.findChild( "Event" ); node; node = node.findNextSibling( "Event" ) )
        {
            auto [event, bEventRead] = XMLFields::readProperties<TelemetryEventDef>( node, context );
            bValid                   = bEventRead && bValid;
            bValid                   = node.reportUnknownChildren( Internal::kArrEventChild, context ) && bValid;
            if ( event._id.empty() )
            {
                bValid = false;
                continue;
            }
            for ( XMLNode fieldNode = node.findChild( "Field" ); fieldNode; fieldNode = fieldNode.findNextSibling( "Field" ) )
            {
                auto [field, bFieldRead] = XMLFields::readProperties<TelemetryFieldDef>( fieldNode, context );
                bValid                   = bFieldRead && bValid;
                const bool bBadName      = field._name.empty() || Internal::isReservedFieldName( field._name.view() ) || event.findField( field._name ) != nullptr;
                if ( bBadName )
                {
                    context.addWarning( "Telemetry.FieldNameInvalid", "event '%#' has an empty, reserved or repeated field name '%#'", event._id.c_str(), field._name.c_str() );
                    bValid = false;
                    continue;
                }
                event._listField.push_back( field );
            }
            bool bDuplicate = false;
            for ( const TelemetryEventDef& other : listEvent )
            {
                bDuplicate = bDuplicate || other._id == event._id;
            }
            if ( bDuplicate )
            {
                context.addWarning( "Telemetry.EventDeclaredTwice", "event '%#' is declared twice", event._id.c_str() );
                bValid = false;
                continue;
            }
            listEvent.push_back( event );
        }
        const int32 schemaVersion = rootParams._version;
        if ( bValid == false )
            return false;
        _listEvent = std::move( listEvent );
        _settings  = settings;
        _version   = MathUtil::max( _version, schemaVersion );
        return true;
    }

    /** @brief 텔레메트리 스키마 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( TelemetrySchema, AssetTypeDef::makeDataFile( "telemetryschema", AssetPathRule{ {}, {}, ".telemetry.xml" }, AssetTypeLoader::of<TelemetrySchema>() ) );
} // namespace sw
