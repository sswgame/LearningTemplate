#include "pch.h"

#include "GameFramework/Kits/Feature/Storage/SQLStore/Runtime/SQL/SQLDriverRegistry.h"

#include "Core/Foundation/BuildConfig.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "GameFramework/Runtime/Foundation/SQL/ISQLDriver.h"

namespace sw
{
    // 이름은 올릴 때 목록이 복사한다. 이미지가 내려간 뒤에도 안내 문구가 죽은 드라이버에 이름을 묻지 않는다.
    SW_DEFINE_LOCKED_REGISTRATION_LIST( SQLDriverEntry::getEntries, const SQLDriverEntry, "SQLDriverRegistry" )

    const utf8* SQLDriverEntry::getEntryName() const
    {
        return _pDriver->getName();
    }

    expected<ISQLDriver*> SQLDriverRegistry::findDriver( string_view driverName )
    {
        const SQLDriverEntry* const pEntry = find( driverName );
        if ( pEntry != nullptr )
            return pEntry->_pDriver;
        const string                             available = joinNames();
        StringBuilder<constant::buffer::kMax256> detailBuilder;
        detailBuilder.appendFormat( "%# (target %#, available: %#)", driverName, build::kTargetName, string_view( available ) );
        return unexpected( Error{ ErrorKind::NotFound, "no such SQL driver in this build target", detailBuilder.view() } );
    }
} // namespace sw
