/**
 * @file ScavengerQuota.h
 * @brief 할당량 주기를 구현합니다. 마감까지 남은 날, 이번 할당량, 채운 양을 관리하고 마감을 판정합니다(채우면 다음 할당량과 보너스, 못 채우면 판이 `MatchResult::Lose` 로 끝난다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Horror/CoopScavenger/ScavengerCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    struct DeterministicRandom32;

    /** @brief 마감 판정의 결과입니다. 판 결과는 `ScavengerQuota::getResult` 가 따로 든다. */
    ENUM()
    enum class ScavengerDeadlineResult : uint8
    {
        NotDue = 0,  ///< 아직 마감 날이 아니며 하루가 줄었다
        QuotaMet,    ///< 다음 주기로 넘어가며, 할당량이 오르고 날이 다시 찬다
        QuotaMissed, ///< 못 채웠다. 판은 `MatchResult::Lose` 로 끝났다
    };

    /**
     * @class ScavengerQuota
     * @brief 리썰 컴퍼니의 할당량입니다. 다음 할당량은 지금 값 + 기본 x (1 + 주기^2 / 가파름) x (1 + 무작위 x (r - 0.5))를 반올림한 값입니다
     *        (주기는 채운 할당량 수이며 갈수록 가파르게 오릅니다). 남은 날이 0 인 날이 마감 날이고, 그날이 끝날 때(`finishDay`) 판정합니다.
     */
    REFLECT()
    class SW_KIT_API ScavengerQuota
    {
    public:
        REFLECT_BODY();

        ScavengerQuota();

        void initialize( const ScavengerQuotaDef& settings );
        /** @brief 회사에 판 값을 더합니다. */
        void addFulfilled( int32 value );
        /** @brief 하루를 끝냅니다. 마감 날이면 판정하고, 아니면 남은 날을 하나 줄입니다. @p outOvertimeBonus 는 넘긴 만큼의 보너스입니다. */
        ScavengerDeadlineResult finishDay( DeterministicRandom32& random, int32& outOvertimeBonus );

        /**
         * @brief 할당량, 채운 양, 남은 날, 주기, 판 결과를 씁니다(리플렉션 상태 칸 — 범위는 칸의 `PROPERTY( Min · Max )`). 설정은 `initialize` 에서 받으므로 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

        int32 getQuota() const { return _quota; }
        int32 getFulfilled() const { return _fulfilled; }
        int32 getDaysLeft() const { return _daysLeft; }
        int32 getCycle() const { return _cycle; }
        /** @brief 할당량이 낸 판 결과입니다. 마감을 못 채우면 `Lose`, 그 전에는 `Ongoing` 이다(이기는 주기 수는 디렉터가 정한다). */
        MatchResult getResult() const { return _result; }

    private:
        /** @brief 주기 @p cycleIndex(0부터)를 채운 뒤의 늘어나는 양을 계산합니다. 무작위 값 r 은 호출하는 쪽이 넘깁니다(테스트와 화면 예고용). */
        FUNCTION( TestCallable )
        int32 computeIncrease( int32 cycleIndex, float32 randomValue ) const;
        FUNCTION( TestCallable )
        bool isMet() const { return _fulfilled >= _quota; }

    private:
        PROPERTY( NoSave )
        ScavengerQuotaDef _settings;
        PROPERTY( RuntimeState, Min = 1 )
        int32 _quota{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _fulfilled{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _daysLeft{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _cycle{ 0 };
        PROPERTY( RuntimeState )
        MatchResult _result{ MatchResult::Ongoing };
    };
} // namespace sw
