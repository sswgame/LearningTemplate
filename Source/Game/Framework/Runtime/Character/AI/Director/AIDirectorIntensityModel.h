/**
 * @file AIDirectorIntensityModel.h
 * @brief 플레이어 긴장도(스트레스) 모델을 정의합니다.
 * @details 감독이 읽는 인터페이스와, 데이터의 신호로 도는 기본 구현이 있다.
 *          레프트 4 데드의 "생존자 긴장도"에 해당한다. 입은 피해와 가까이서 쓰러뜨림이 긴장도를 올리고, 싸움이 끝나고 잠시 뒤부터 식는다.
 *          게임은 자기 모델을 `IAIDirectorIntensityModel` 로 끼울 수 있다. 끼우지 않으면 프로필의 `<Intensity>` 로 도는 기본 모델을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AIDirectorIntensityDef;

    class Archive;
    class ValidationContext;

    /**
     * @class IAIDirectorIntensityModel
     * @brief 감독이 읽는 긴장도 모델입니다. 감독은 `update` 를 프레임마다 한 번 부르고 값을 읽기만 하며, 신호는 게임이 모델에 직접 넣습니다.
     * @details 리플렉션에 추상 기반으로 등록한다 — 리플렉션 파생(`AIDirectorIntensityModel`)의 부모 사슬이 끊기지 않게(`TypeCastUtil::castTo` · 상속 병합).
     */
    REFLECT( Abstract )
    class SW_GAME_API IAIDirectorIntensityModel
    {
    public:
        REFLECT_BODY();

        IAIDirectorIntensityModel()                                              = default;
        IAIDirectorIntensityModel( const IAIDirectorIntensityModel& )            = default;
        IAIDirectorIntensityModel& operator=( const IAIDirectorIntensityModel& ) = default;
        virtual ~IAIDirectorIntensityModel()                                     = default;

        /** @brief 시간을 흘립니다. 긴장도가 식고 초당 신호가 쌓입니다. */
        virtual void update( float32 deltaTime ) = 0;
        /** @brief 지금 긴장도입니다(0 이상). */
        virtual float32 getIntensity() const = 0;
        /** @brief 마지막 싸움 신호 뒤 지난 시간(s)입니다. 한 번도 싸우지 않았으면 비어 있고, 어떤 "조용한 시간" 조건도 채운 것으로 본다. */
        virtual optional<float32> getCalmSeconds() const = 0;
        /** @brief 신호 값을 반환합니다. 보상 풀의 "필요"가 읽으며, 모르는 신호면 0 입니다. */
        virtual float32 getSignal( const hashed_string& signalID ) const = 0;
    };

    /**
     * @class AIDirectorIntensityModel
     * @brief `<Intensity>` 의 신호로 도는 기본 모델입니다.
     * @details 긴장도는 쌓인 스트레스와 Level 신호 바닥의 합 중 큰 값이며 상한은 `max` 이다.
     *          스트레스는 Impulse(한 번)와 Rate(초마다)로 쌓이고, 마지막 싸움 신호 뒤 `decayDelay` 초가 지나면 `decayPerSecond` 로 식는다.
     *          정의는 빌려 쓴다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API AIDirectorIntensityModel final : public IAIDirectorIntensityModel
    {
    public:
        REFLECT_BODY();

        static constexpr utf8 kEnemiesNearSignal[] = "enemiesNear"; ///< 플레이어 · 거점 가까이의 적 수(Rate). 프로필이 이 신호를 두지 않으면 긴장도에 넣지 않는다

        AIDirectorIntensityModel();

        /** @brief 정의(빌려 씀)를 정하고 처음으로 돌립니다. */
        void initialize( const AIDirectorIntensityDef* pDef );
        /** @brief 스트레스, 신호, 싸움 시계를 처음으로 돌립니다. 판을 다시 시작할 때 씁니다. */
        void reset();
        /** @brief Impulse 신호에 @p amount 를 넣습니다. 모르는 신호이거나 Impulse 가 아니거나 값이 NaN · 무한대면 false 입니다. */
        bool addSignal( const hashed_string& signalID, float32 amount );
        /** @brief Rate 와 Level 신호의 지금 값을 정합니다. 모르는 신호이거나 Impulse 거나 값이 NaN · 무한대면 false 입니다. */
        bool setSignal( const hashed_string& signalID, float32 value );

        void              update( float32 deltaTime ) override;
        float32           getIntensity() const override;
        optional<float32> getCalmSeconds() const override { return _calmElapsed; }
        float32           getSignal( const hashed_string& signalID ) const override;
        float32           getStress() const { return _stress; }
        /**
         * @brief 스트레스, 신호 값, 싸움 뒤 시간(리플렉션 상태 칸 — 하한은 칸의 `PROPERTY( Min )`)을 씁니다. 상한과 신호 수는 정의라 읽기 검사가 본다.
         *        `writeState` 의 바이트로 상태를 바꿉니다. 신호 수가 정의와 다르면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다(신호 수 · 스트레스 상한은 정의, 평온 시간은 0 이상). 모델을 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;

    private:
        [[nodiscard]] optional<int32> findSignalIndex( const hashed_string& signalID ) const;
        void                          recordCombat();
        float32                       computeLevelFloor() const;

    private:
        PROPERTY( RuntimeState )
        vector<float32>               _listSignalValue{}; ///< 신호마다(Impulse 는 마지막에 넣은 양)
        const AIDirectorIntensityDef* _pDef;
        PROPERTY( RuntimeState, Min = 0 )
        float32 _stress{ 0.0f };
        /// 마지막 전투 뒤 흐른 시간(s)입니다. 걸음마다 deltaTime 을 쌓는 누적이라 float 다. 싸운 적이 없으면 비어 있다(처음부터 식은 상태로 시작한다).
        PROPERTY( RuntimeState )
        optional<float32> _calmElapsed{};
    };
} // namespace sw
