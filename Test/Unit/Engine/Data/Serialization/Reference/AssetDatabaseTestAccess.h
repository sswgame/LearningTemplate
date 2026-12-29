/**
 * @file AssetDatabaseTestAccess.h
 * @brief 테스트가 `AssetDatabase` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#if defined( SW_SHIPPING )
    #error "AssetDatabaseTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetDatabaseTestAccess @brief `AssetDatabase` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetDatabaseTestAccess
    {
        static optional<string>    findPath( const AssetDatabase& self, const AssetGUID& guid ) { return self.findPath( guid ); }
        static optional<AssetGUID> findGUID( const AssetDatabase& self, string_view assetID ) { return self.findGUID( assetID ); }
        static size_t              getCount( const AssetDatabase& self ) { return self._mapGUIDToPath.size(); }
        static AssetDatabase       create( const vector<AssetIdentityFile>& listFile, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outListIssue ) { return AssetDatabase::create( listFile, rules, outListIssue ); }
    };
} // namespace sw
