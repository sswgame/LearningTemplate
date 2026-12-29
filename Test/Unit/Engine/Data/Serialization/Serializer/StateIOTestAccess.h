/**
 * @file StateIOTestAccess.h
 * @brief 테스트가 `StateIO` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/VectorMath.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

#if defined( SW_SHIPPING )
    #error "StateIOTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct StateIOTestAccess @brief `StateIO` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct StateIOTestAccess
    {
        static void validateStateLayout( const TypeInfo& type, ValidationContext& context ) { StateIO::validateStateLayout( type, context ); }

        template <typename T>
        static void writeReflectedHeader( Archive& outArchive )
        {
            const TypeInfo& type = StateIO::requireReflectedType( ReflectTypeName::typeFullyQualifiedName<T>() );
            StateIO::writeReflectedHeader( type, StateIO::findReflectedLayoutHash( type ), outArchive );
        }
        static uint64 computeReflectedLayoutHash( const TypeInfo& type ) { return StateIO::computeReflectedLayoutHash( type ); }
        static void   writeSection( Archive& outArchive, const StateFormatDesc& format, const Archive& body ) { StateIO::writeSection( outArchive, format, body ); }
        static bool   readExpectedSection( Archive& archive, const StateFormatDesc& format, Archive& outBody ) { return StateIO::readExpectedSection( archive, format, outBody ); }
        static bool   upgradeSectionBody( const StateFormatDesc& format, uint32 fromVersion, Archive& inoutBody ) { return StateIO::upgradeSectionBody( format, fromVersion, inoutBody ); }
        static void   writeInt2( Archive& outArchive, const int2& value ) { StateIO::writeInt2( outArchive, value ); }
        static void   writeRandom( Archive& outArchive, const DeterministicRandom32& random ) { StateIO::writeRandom( outArchive, random ); }
        static void   writeStepTimer( Archive& outArchive, const FixedStepTimer& timer ) { StateIO::writeStepTimer( outArchive, timer ); }
        static bool   readStepTimer( Archive& archive, FixedStepTimer& inoutTimer ) { return StateIO::readStepTimer( archive, inoutTimer ); }
        static void   writeCountdown( Archive& outArchive, const Countdown& countdown ) { StateIO::writeCountdown( outArchive, countdown ); }
        static void   writeRateAccumulator( Archive& outArchive, const RateAccumulator& accumulator ) { StateIO::writeRateAccumulator( outArchive, accumulator ); }
        static bool   readRateAccumulator( Archive& archive, RateAccumulator& outAccumulator ) { return StateIO::readRateAccumulator( archive, outAccumulator ); }
    };
} // namespace sw
