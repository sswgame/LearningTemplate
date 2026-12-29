/**
 * @file DerivedDataCacheTestAccess.h
 * @brief 테스트가 임시 폴더 층으로 DDC 를 만드는 창구입니다(제품 코드는 `DerivedDataCache::open` 만 쓴다 — 층 목록 생성자는 열쇠를 받는다).
 */
#pragma once
#include "Engine/Data/Asset/Cook/CookRecord.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    /** @struct DerivedDataCacheTestAccess @brief 파일 머리말 참고. */
    struct DerivedDataCacheTestAccess : private PassKeyAccess<DerivedDataCacheConstructKey>
    {
        static constexpr const utf8* kValidateEntry = "validateEntry";

        static DerivedDataCache      make( vector<DerivedDataLayer> listLayer ) { return DerivedDataCache{ std::move( listLayer ), makeKey() }; }
        static DerivedDataEntryState validateEntry( const AbsolutePath& path, string_view keyDescription, vector<uint8>& outBytes, uint64& outPayloadHash ) { return test::ReflectedMethod<DerivedDataEntryState( const AbsolutePath&, string_view, vector<uint8>&, uint64& )>::callStatic<DerivedDataCache>( kValidateEntry, path, keyDescription, outBytes, outPayloadHash ); }
    };
} // namespace sw
