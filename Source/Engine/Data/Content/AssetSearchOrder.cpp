#include "pch.h"

#include "Engine/Data/Content/AssetSearchOrder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetPaths.h"

namespace sw
{
    AssetSearchOrder::AssetSearchOrder( vector<string> listDomain )
        : _listDomain{ std::move( listDomain ) }
    {
    }

    expected<AssetSearchOrder> AssetSearchOrder::make( const vector<string>& listDomain )
    {
        if ( listDomain.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "_listAssetSearchPriority is empty - no asset can be found", {} } );
        vector<string> listLowered;
        listLowered.reserve( listDomain.size() );
        for ( const string& domain : listDomain )
        {
            string lowered = StringUtil::toLower( string_view{ domain } );
            if ( AssetPaths::isSearchDomain( lowered ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "_listAssetSearchPriority names an unknown domain (ContentFolders.json _domains, dlc, each optionally after dev/)", domain } );
            if ( VectorUtil::contains( listLowered, lowered ) )
                return unexpected( Error{ Error::Type::InvalidArgument, "_listAssetSearchPriority names a domain twice", domain } );
            listLowered.push_back( std::move( lowered ) );
        }
        return AssetSearchOrder{ std::move( listLowered ) };
    }

    optional<int32> AssetSearchOrder::findPriority( string_view domain ) const
    {
        const optional<size_t> index = VectorUtil::findIndexIf( _listDomain, [domain]( const string& listed )
        { return StringUtil::equals( domain, listed, TextCase::IgnoreCase ) || AssetPaths::isUnderDomain( domain, listed ); } );
        return index.has_value() ? optional<int32>{ static_cast<int32>( _listDomain.size() - *index ) * kStep } : nullopt;
    }
} // namespace sw
