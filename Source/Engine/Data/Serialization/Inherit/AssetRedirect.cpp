#include "pch.h"

#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLElementValueRead.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw
{
    namespace
    {
        struct AssetRedirectInternal
        {
            /** @brief 표의 줄을 모으는 쪽입니다(원소 이름 표의 손 읽기). 틀린 줄은 `경로:줄:` 로 문맥에 적고 건너뛴다. */
            struct RowReader
            {
                XMLSourceText                 _source;
                vector<AssetIdentityRedirect> _listRow;

                bool readIdentityRow( const XMLNode& node, ValidationContext& context )
                {
                    const PropertyReadResult<AssetIdentityRedirectDef> def = XMLFields::readProperties<AssetIdentityRedirectDef>( node, _source, context );
                    if ( def._bValid == false )
                        return false;
                    const optional<AssetIdentityRedirect> redirect = def._value.parse();
                    const bool                            bBad     = redirect.has_value() == false || redirect->_from == redirect->_to;
                    const bool                            bTwice   = bBad == false && ContainerUtil::containsIf( _listRow, [&redirect]( const AssetIdentityRedirect& row )
                    { return row._from == redirect->_from; } );
                    if ( bBad || bTwice )
                    {
                        StringBuilder<constant::buffer::kMax256> message;
                        message.appendFormat( "<%# from='%#' to='%#'> needs two different GUIDs and one row per 'from'", AssetRedirect::kIdentityRedirectElement, def._value._from, def._value._to );
                        _source.addError( context, "AssetRedirect.IdentityRowInvalid", node, message.view() );
                        return false;
                    }
                    _listRow.push_back( *redirect );
                    return true;
                }
            };
        };
    } // namespace

    optional<AssetIdentityRedirect> AssetIdentityRedirectDef::parse() const
    {
        const optional<AssetGUID> from = AssetGUID::tryParse( _from );
        const optional<AssetGUID> to   = AssetGUID::tryParse( _to );
        if ( from.has_value() == false || to.has_value() == false )
            return nullopt;
        return AssetIdentityRedirect{ *from, *to };
    }

    AssetIdentityRedirectDef AssetIdentityRedirectDef::make( const AssetIdentityRedirect& redirect )
    {
        AssetIdentityRedirectDef def;
        def._from = redirect._from.toString();
        def._to   = redirect._to.toString();
        return def;
    }

    expected<vector<AssetIdentityRedirect>> AssetRedirect::parseIdentityRows( string_view text, string_view sourceName )
    {
        using Internal = AssetRedirectInternal;
        const Error malformed{ Error::Type::InvalidArgument, "the asset redirect table is malformed", sourceName };
        XMLDocument doc;
        if ( doc.parse( text, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "AssetRedirect.NotXML", "Asset redirect table '%#' could not be parsed: %#", sourceName, doc.getLastError() );
            return unexpected( malformed );
        }
        const XMLNode root = doc.getRoot( kRootElement );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "AssetRedirect.WrongRoot", "Asset redirect table '%#' has no <%#> root", sourceName, kRootElement );
            return unexpected( malformed );
        }
        using Element                          = XMLElementRow<Internal::RowReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&Internal::RowReader::readIdentityRow>( kIdentityRedirectElement ),
        };
        Internal::RowReader reader{
            XMLSourceText{ sourceName, text },
            {}
        };
        ValidationContext          issues;
        const XMLElementReadResult rows = XMLElementReadResult::readChildren( reader, root, issues, kArrElement, reader._source );
        // 줄이 오류를 적지 않고 져도 표를 받지 않는다.
        if ( issues.report() == false || rows.isClean() == false )
            return unexpected( malformed );
        return std::move( reader._listRow );
    }

    string AssetRedirect::makeTableID( string_view assetID )
    {
        // `/` 가 없는 id 는 그 글 자체가 도메인 머리다(파이썬 `make_redirect_table_id` 와 같은 사례 파일).
        const AssetPaths::DomainParts parts = AssetPaths::parseDomain( assetID );
        return AssetPaths::makeAssetID( parts._domain.empty() ? assetID : parts._domain, kFileName );
    }

    bool AssetRedirect::isTable( string_view assetID )
    {
        return PathUtil::getFileNamePart( assetID ) == kFileName;
    }
} // namespace sw
