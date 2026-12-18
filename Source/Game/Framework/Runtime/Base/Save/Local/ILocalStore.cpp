#include "pch.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStore.h"

#include "Game/Framework/Runtime/Base/Save/Local/ILocalStoreBackend.h"

namespace sw
{
    namespace
    {
        struct LocalStoreInternal
        {
            static bool isSlotCharacter( utf8 character )
            {
                const bool bLower = 'a' <= character && character <= 'z';
                const bool bDigit = '0' <= character && character <= '9';
                return bLower || bDigit || character == '_' || character == '.' || character == '-';
            }

            /** @brief 마디 하나 — 비지 않고, `.` 으로 시작하지 않고(`..` · 숨은 파일), 허용 글자만. */
            static bool isValidSegment( string_view segment )
            {
                if ( segment.empty() || segment[0] == '.' )
                    return false;
                for ( const utf8 character : segment )
                {
                    if ( isSlotCharacter( character ) == false )
                        return false;
                }
                return true;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    uint64 ILocalStore::submitRead( string_view slot, LocalStoreSeal seal )
    {
        LocalStoreRequest request;
        request._slot         = string( slot );
        request._params._seal = seal;
        request._operation    = LocalStoreOperation::Read;
        return submit( std::move( request ) );
    }

    uint64 ILocalStore::submitWrite( string_view slot, vector<uint8> bytes, const LocalStoreWriteParams& params )
    {
        LocalStoreRequest request;
        request._bytes     = std::move( bytes );
        request._slot      = string( slot );
        request._params    = params;
        request._operation = LocalStoreOperation::Write;
        return submit( std::move( request ) );
    }

    uint64 ILocalStore::submitErase( string_view slot )
    {
        LocalStoreRequest request;
        request._slot      = string( slot );
        request._operation = LocalStoreOperation::Erase;
        return submit( std::move( request ) );
    }

    uint64 ILocalStore::submitList( string_view groupPrefix )
    {
        LocalStoreRequest request;
        request._slot      = string( groupPrefix );
        request._operation = LocalStoreOperation::List;
        return submit( std::move( request ) );
    }

    bool ILocalStore::isValidSlotName( string_view slot )
    {
        if ( slot.empty() || static_cast<int32>( slot.size() ) > kMaxSlotNameSize )
            return false;
        const size_t separator = slot.find( '/' );
        if ( separator == string_view::npos )
            return LocalStoreInternal::isValidSegment( slot );
        return LocalStoreInternal::isValidSegment( slot.substr( 0, separator ) ) && LocalStoreInternal::isValidSegment( slot.substr( separator + 1 ) );
    }

    bool ILocalStore::isValidGroupPrefix( string_view groupPrefix )
    {
        if ( groupPrefix.empty() )
            return true;
        const bool bEndsWithSeparator = groupPrefix.back() == '/' && static_cast<int32>( groupPrefix.size() ) <= kMaxSlotNameSize;
        return bEndsWithSeparator && LocalStoreInternal::isValidSegment( groupPrefix.substr( 0, groupPrefix.size() - 1 ) );
    }
} // namespace sw
