/**
 * @file AssetDatabaseTestAccess.h
 * @brief 테스트가 `AssetDatabase` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "AssetDatabaseTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct AssetDatabaseTestAccess @brief `AssetDatabase` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetDatabaseTestAccess
    {
        static constexpr const utf8* kFindPath = "findPath";
        static constexpr const utf8* kFindGUID = "findGUID";
        static constexpr const utf8* kMapGUIDToPathField = "_mapGUIDToPath";
        static constexpr const utf8* kCreate = "create";

        static optional<string>    findPath( const AssetDatabase& self, const AssetGUID& guid ) { return test::ReflectedMethod<optional<string>( const AssetGUID& )>::call( self, kFindPath, guid ); }
        static optional<AssetGUID> findGUID( const AssetDatabase& self, string_view assetID ) { return test::ReflectedMethod<optional<AssetGUID>( string_view )>::call( self, kFindGUID, assetID ); }
        static size_t              getCount( const AssetDatabase& self ) { return test::ReflectedFieldRead::readReference<unordered_map<AssetGUID, string>>( self, kMapGUIDToPathField ).size(); }
        static AssetDatabase       create( const vector<AssetIdentityFile>& listFile, const AssetIdentityRules& rules, vector<AssetIdentityIssue>& outListIssue ) { return test::ReflectedMethod<AssetDatabase( const vector<AssetIdentityFile>&, const AssetIdentityRules&, vector<AssetIdentityIssue>& )>::callStatic<AssetDatabase>( kCreate, listFile, rules, outListIssue ); }
    };
} // namespace sw
