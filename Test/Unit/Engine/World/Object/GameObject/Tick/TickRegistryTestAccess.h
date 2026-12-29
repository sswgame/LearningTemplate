/**
 * @file TickRegistryTestAccess.h
 * @brief 테스트가 `TickRegistry` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/World/Object/GameObject/Tick/TickRegistry.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "TickRegistryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TickRegistryTestAccess @brief `TickRegistry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TickRegistryTestAccess
    {
        static constexpr const utf8* kSetBatchPathEnabled = "setBatchPathEnabled";
        static constexpr const utf8* kPrerequisiteCountField = "_prerequisiteCount";
        static constexpr const utf8* kGetStageItemCount = "getStageItemCount";

        static void   setBatchPathEnabled( TickRegistry& self, bool bEnabled ) { test::ReflectedMethod<void( bool )>::call( self, kSetBatchPathEnabled, bEnabled ); }
        static bool   hasPrerequisites( const TickRegistry& self ) { return test::ReflectedFieldRead::read<uint32>( self, kPrerequisiteCountField ) > 0; }
        static uint32 getStageItemCount( const TickRegistry& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetStageItemCount ); }
    };
} // namespace sw
