/**
 * @file ParkExhibit.h
 * @brief 동물 우리(주 타이쿤의 적합도 · 번식 · 탈출)의 상태입니다.
 * @details 규칙을 돌리는 것은 `ThemeParkSimulation` 입니다(`ThemeParkSimulationOperations.cpp`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 우리 환경의 구성(0..1)입니다. */
    REFLECT()
    struct ParkHabitat
    {
        REFLECT_BODY();

        static constexpr int32 kFeatureCount = 3; ///< 구성 항목 수

        PROPERTY( Min = 0, Max = 1 )
        float32 _grass{ 0.5f }; ///< 풀밭(나머지는 흙 · 바위)
        PROPERTY( Min = 0, Max = 1 )
        float32 _foliage{ 0.5f }; ///< 식생
        PROPERTY( Min = 0, Max = 1 )
        float32 _water{ 0.2f };
    };

    /**
     * @brief 동물 우리 하나의 상태입니다. 관람 줄 · 정원 · 요금은 같은 번호의 `ParkRide`(`_bExhibit`)가 갖고, 탈출 중인지도 그 놀이기구의 `_bAnimalLoose` 입니다.
     */
    REFLECT()
    struct ParkExhibit
    {
        REFLECT_BODY();

        PROPERTY()
        ParkHabitat _habitat{};
        PROPERTY()
        ParkHabitat _preferred{}; ///< 그 동물이 좋아하는 구성
        PROPERTY( Min = 0 )
        float32 _area{ 64.0f }; ///< 면적(m²)
        PROPERTY( Min = 1 )
        float32 _spacePerAnimal{ 16.0f }; ///< 한 마리가 바라는 면적(m²)
        PROPERTY( Min = 0 )
        float32 _baseExcitement{ 4.0f }; ///< 행복이 1 일 때의 관람 흥분 바탕
        PROPERTY( Min = 0, Max = 1 )
        float32 _happiness{ 0.7f };
        PROPERTY( Min = 0 )
        float32 _breedProgress{ 0.0f }; ///< 번식 조건이 이어진 시간(s)
        PROPERTY( Min = 0 )
        float32 _unhappyElapsed{ 0.0f }; ///< 불행이 이어진 시간(s)
        PROPERTY( Min = 0 )
        float32 _looseElapsed{ 0.0f }; ///< 탈출한 뒤 지난 시간(s)
        PROPERTY( Min = -1 )
        int32 _rideIndex{ constant::invalid_index::kInt32 };
        PROPERTY( Min = 0 )
        int32 _animalCount{ 2 };
        PROPERTY( Min = 1 )
        int32 _maxAnimals{ 4 };

        /** @brief 적합도(0..1)입니다. 면적이 모자라면 깎이고, 구성이 좋아하는 값에서 멀수록 깎입니다. */
        float32 computeWelfare() const
        {
            const float32 wanted = static_cast<float32>( MathUtil::max( 1, _animalCount ) ) * MathUtil::max( 1.0f, _spacePerAnimal );
            const float32 gap    = MathUtil::abs( _habitat._grass - _preferred._grass ) + MathUtil::abs( _habitat._foliage - _preferred._foliage ) +
                                   MathUtil::abs( _habitat._water - _preferred._water );
            return MathUtil::saturate( _area / wanted ) * MathUtil::saturate( 1.0f - gap / static_cast<float32>( ParkHabitat::kFeatureCount ) );
        }
    };
} // namespace sw
