/**
 * @file StateIOTestAccess.h
 * @brief 테스트가 `StateIO` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/RateAccumulator.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "StateIOTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct StateIOTestAccess @brief `StateIO` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StateIOTestAccess
    {
        static constexpr const utf8* kValidateStateLayout = "validateStateLayout";
        static constexpr const utf8* kRequireReflectedType = "requireReflectedType";
        static constexpr const utf8* kWriteReflectedHeader = "writeReflectedHeader";
        static constexpr const utf8* kFindReflectedLayoutHash = "findReflectedLayoutHash";
        static constexpr const utf8* kComputeReflectedLayoutHash = "computeReflectedLayoutHash";
        static constexpr const utf8* kWriteSection = "writeSection";
        static constexpr const utf8* kReadExpectedSection = "readExpectedSection";
        static constexpr const utf8* kUpgradeSectionBody = "upgradeSectionBody";
        static constexpr const utf8* kWriteInt2 = "writeInt2";
        static constexpr const utf8* kWriteRandom = "writeRandom";
        static constexpr const utf8* kWriteStepTimer = "writeStepTimer";
        static constexpr const utf8* kReadStepTimer = "readStepTimer";
        static constexpr const utf8* kWriteCountdown = "writeCountdown";
        static constexpr const utf8* kWriteRateAccumulator = "writeRateAccumulator";
        static constexpr const utf8* kReadRateAccumulator = "readRateAccumulator";

        static void validateStateLayout( const TypeInfo& type, ValidationContext& context ) { test::ReflectedMethod<void( const TypeInfo&, ValidationContext& )>::callStatic<StateIO>( kValidateStateLayout, type, context ); }

        template <typename T>
        static void writeReflectedHeader( Archive& outArchive )
        {
            const TypeInfo& type = test::ReflectedMethod<const TypeInfo&( const hashed_string& )>::callStatic<StateIO>( kRequireReflectedType, ReflectTypeName::typeFullyQualifiedName<T>() );
            test::ReflectedMethod<void( const TypeInfo&, uint64, Archive& )>::callStatic<StateIO>( kWriteReflectedHeader, type, test::ReflectedMethod<uint64( const TypeInfo& )>::callStatic<StateIO>( kFindReflectedLayoutHash, type ), outArchive );
        }
        static uint64 computeReflectedLayoutHash( const TypeInfo& type ) { return test::ReflectedMethod<uint64( const TypeInfo& )>::callStatic<StateIO>( kComputeReflectedLayoutHash, type ); }
        static void   writeSection( Archive& outArchive, const StateFormatDesc& format, const Archive& body ) { test::ReflectedMethod<void( Archive&, const StateFormatDesc&, const Archive& )>::callStatic<StateIO>( kWriteSection, outArchive, format, body ); }
        static bool   readExpectedSection( Archive& archive, const StateFormatDesc& format, Archive& outBody ) { return test::ReflectedMethod<bool( Archive&, const StateFormatDesc&, Archive& )>::callStatic<StateIO>( kReadExpectedSection, archive, format, outBody ); }
        static bool   upgradeSectionBody( const StateFormatDesc& format, uint32 fromVersion, Archive& inoutBody ) { return test::ReflectedMethod<bool( const StateFormatDesc&, uint32, Archive& )>::callStatic<StateIO>( kUpgradeSectionBody, format, fromVersion, inoutBody ); }
        static void   writeInt2( Archive& outArchive, const int2& value ) { test::ReflectedMethod<void( Archive&, const int2& )>::callStatic<StateIO>( kWriteInt2, outArchive, value ); }
        static void   writeRandom( Archive& outArchive, const DeterministicRandom32& random ) { test::ReflectedMethod<void( Archive&, const DeterministicRandom32& )>::callStatic<StateIO>( kWriteRandom, outArchive, random ); }
        static void   writeStepTimer( Archive& outArchive, const FixedStepTimer& timer ) { test::ReflectedMethod<void( Archive&, const FixedStepTimer& )>::callStatic<StateIO>( kWriteStepTimer, outArchive, timer ); }
        static bool   readStepTimer( Archive& archive, FixedStepTimer& inoutTimer ) { return test::ReflectedMethod<bool( Archive&, FixedStepTimer& )>::callStatic<StateIO>( kReadStepTimer, archive, inoutTimer ); }
        static void   writeCountdown( Archive& outArchive, const Countdown& countdown ) { test::ReflectedMethod<void( Archive&, const Countdown& )>::callStatic<StateIO>( kWriteCountdown, outArchive, countdown ); }
        static void   writeRateAccumulator( Archive& outArchive, const RateAccumulator& accumulator ) { test::ReflectedMethod<void( Archive&, const RateAccumulator& )>::callStatic<StateIO>( kWriteRateAccumulator, outArchive, accumulator ); }
        static bool   readRateAccumulator( Archive& archive, RateAccumulator& outAccumulator ) { return test::ReflectedMethod<bool( Archive&, RateAccumulator& )>::callStatic<StateIO>( kReadRateAccumulator, archive, outAccumulator ); }
    };
} // namespace sw
