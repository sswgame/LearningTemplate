#include "pch.h"

#include "Engine/Serialization/Inherit/AssetRedirect.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"

namespace sw
{
    namespace
    {
        struct AssetRedirectInternal
        {
            static constexpr const utf8* kIdentityRedirectElement = "IdentityRedirect";

            /** @brief 표의 줄을 모으는 쪽입니다(원소 이름 표의 손 읽기). 틀린 줄은 `경로:줄:` 로 문맥에 적고 건너뛴다. */
            struct RowReader
            {
                XMLSourceText                 _source;
                vector<AssetIdentityRedirect> _listRow;

                bool readIdentityRow( const XMLNode& node, ValidationContext& context )
                {
                    const optional<AssetGUID> from   = AssetGUID::tryParse( node.getAttributeText( "from" ) );
                    const optional<AssetGUID> to     = AssetGUID::tryParse( node.getAttributeText( "to" ) );
                    const bool                bBad   = from.has_value() == false || to.has_value() == false || *from == *to;
                    const bool                bTwice = bBad == false && VectorUtil::containsIf( _listRow, [&from]( const AssetIdentityRedirect& row )
                                   { return row._from == *from; } );
                    if ( bBad || bTwice )
                    {
                        StringBuilder<constant::buffer::kMax256> message;
                        message.appendFormat( "<%# from='%#' to='%#'> needs two different GUIDs and one row per 'from'", kIdentityRedirectElement, node.getAttributeText( "from" ), node.getAttributeText( "to" ) );
                        _source.addError( context, "AssetRedirect.IdentityRowInvalid", node, message.view() );
                        return false;
                    }
                    _listRow.push_back( AssetIdentityRedirect{ *from, *to } );
                    return true;
                }
            };
        };
    } // namespace

    expected<vector<AssetIdentityRedirect>> AssetRedirect::parseIdentityRows( string_view text, string_view sourceName )
    {
        using Internal = AssetRedirectInternal;
        const Error malformed{ ErrorKind::InvalidArgument, "the asset redirect table is malformed", sourceName };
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
            Element::of<&Internal::RowReader::readIdentityRow>( Internal::kIdentityRedirectElement ),
        };
        Internal::RowReader reader{
            XMLSourceText{ sourceName, text },
            {}
        };
        ValidationContext issues;
        (void)XMLElementReadResult::readChildren( reader, root, issues, kArrElement, reader._source );
        if ( issues.report() == false )
            return unexpected( malformed );
        return std::move( reader._listRow );
    }

    string AssetRedirect::makeTableID( string_view assetID, const vector<string>& listPackDomain )
    {
        const size_t firstSlash = assetID.find( '/' );
        string_view  domain     = assetID.substr( 0, firstSlash );
        const bool   bPack      = VectorUtil::containsIf( listPackDomain, [domain]( const string& pack )
               { return string_view( pack ) == domain; } );
        if ( firstSlash != string_view::npos && bPack )
            domain = assetID.substr( 0, assetID.find( '/', firstSlash + 1 ) ); // 팩 도메인은 두 마디다(`game/<팩>`) — 검색 순서의 "game" 이 활성 팩 뿌리다
        return AssetPaths::makeAssetID( domain, kFileName );
    }

    bool AssetRedirect::isTable( string_view assetID )
    {
        return PathText::getFileNamePart( assetID ) == kFileName;
    }
} // namespace sw
