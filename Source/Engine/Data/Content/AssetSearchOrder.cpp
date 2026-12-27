#include "pch.h"

#include "Engine/Data/Content/AssetSearchOrder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw
{
    AssetSearchOrder::AssetSearchOrder( vector<string> domains )
        : _domains{ std::move( domains ) }
    {
    }

    expected<AssetSearchOrder> AssetSearchOrder::make( const vector<string>& domains )
    {
        if ( domains.empty() )
            return unexpected( Error{ ErrorType::InvalidArgument, "_assetSearchPriorities is empty - no asset can be found", {} } );
        vector<string> loweredList;
        loweredList.reserve( domains.size() );
        for ( const string& domain : domains )
        {
            string lowered = StringUtil::toLower( string_view{ domain } );
            if ( AssetPaths::isSearchDomain( lowered ) == false )
                return unexpected( Error{ ErrorType::InvalidArgument, "_assetSearchPriorities names an unknown domain (ContentFolders.json _domains, dlc, each optionally after dev/)", domain } );
            if ( VectorUtil::contains( loweredList, lowered ) )
                return unexpected( Error{ ErrorType::InvalidArgument, "_assetSearchPriorities names a domain twice", domain } );
            loweredList.push_back( std::move( lowered ) );
        }
        return AssetSearchOrder{ std::move( loweredList ) };
    }

    optional<int32> AssetSearchOrder::findPriority( string_view domain ) const
    {
        const optional<size_t> index = VectorUtil::findIndexIf( _domains, [domain]( const string& listed )
        { return StringUtil::equals( domain, listed, TextCase::IgnoreCase ) || AssetPaths::isUnderDomain( domain, listed ); } );
        return index.has_value() ? optional<int32>{ static_cast<int32>( _domains.size() - *index ) * kStep } : nullopt;
    }
} // namespace sw
