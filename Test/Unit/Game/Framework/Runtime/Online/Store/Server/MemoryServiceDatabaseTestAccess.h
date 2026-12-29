/**
 * @file MemoryServiceDatabaseTestAccess.h
 * @brief 테스트가 `MemoryServiceDatabase` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "MemoryServiceDatabaseTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MemoryServiceDatabaseTestAccess @brief `MemoryServiceDatabase` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemoryServiceDatabaseTestAccess
    {
        static constexpr const utf8* kMutexField = "_mutex";
        static constexpr const utf8* kArmedFaultField = "_armedFault";
        static constexpr const utf8* kFaultSkipCountField = "_faultSkipCount";
        static constexpr const utf8* kCommitCountField = "_commitCount";
        static constexpr const utf8* kMapTableField = "_mapTable";

        static void armFault( MemoryServiceDatabase& self, ServiceStoreFault fault, int32 skipCount = 0 )
        {
            scoped_lock<mutex> lock{ test::ReflectedFieldRead::edit<mutex>( self, kMutexField ) };
            test::ReflectedFieldRead::edit<ServiceStoreFault>( self, kArmedFaultField )     = fault;
            test::ReflectedFieldRead::write<int32>( self, kFaultSkipCountField, MathUtil::max( skipCount, 0 ) );
        }

        static uint64 getCommitCount( const MemoryServiceDatabase& self )
        {
            scoped_lock<mutex> lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            return test::ReflectedFieldRead::read<uint64>( self, kCommitCountField );
        }

        static uint64 computeContentHash( const MemoryServiceDatabase& self )
        {
            scoped_lock<mutex>     lock{ const_cast<mutex&>( test::ReflectedFieldRead::readReference<mutex>( self, kMutexField ) ) };
            vector<hashed_string> listTable;
            listTable.reserve( test::ReflectedFieldRead::readReference<unordered_map<hashed_string, MemoryServiceDatabase::Table>>( self, kMapTableField ).size() );
            for ( const auto& [table, entries] : test::ReflectedFieldRead::readReference<unordered_map<hashed_string, MemoryServiceDatabase::Table>>( self, kMapTableField ) )
            {
                if ( entries.empty() == false )
                    listTable.push_back( table );
            }
            VectorUtil::sort( listTable, HashedStringLexicalLess{} );
            // 칸마다 길이를 앞에 둔다. 이어 붙이기만 하면 키 "ab" + 값 "c" 와 키 "a" + 값 "bc" 가 같은 해시가 된다.
            Hasher hasher;
            for ( const hashed_string& table : listTable )
            {
                hasher.add( table );
                for ( const auto& [key, entry] : test::ReflectedFieldRead::readReference<unordered_map<hashed_string, MemoryServiceDatabase::Table>>( self, kMapTableField ).find( table )->second )
                {
                    hasher.add( key, TextCase::Exact );
                    hasher.add( static_cast<uint64>( entry._bytes.size() ) );
                    hasher.add( entry._bytes.reveal().data(), entry._bytes.size() );
                }
            }
            return hasher.finish();
        }
    };
} // namespace sw
