/**
 * @file EditorCurveView.h
 * @brief 커브 편집기의 화면 ↔ 커브 좌표 계산입니다(ImGui 없음 — EditorTest 가 테스트합니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Curve/BlendCurve.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct FloatCurve;
    struct FloatCurveKey;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct EditorCurveView
     * @brief 커브 편집기 화면 하나의 보이는 범위입니다. 시간은 오른쪽으로, 값은 위로 늘어납니다(화면 y 는 아래로 늘어난다).
     * @details 키 · 접선 손잡이 맞힘, 화면 맞추기(F), 확대(휠) · 이동(가운데 끌기), 격자 눈금 간격을 셉니다. 그리기는 `EditorCurveEditorState` 가 합니다.
     */
    REFLECT( DevReflect )
    struct SW_EDITOR_API EditorCurveView
    {
        REFLECT_BODY( DevReflect );
        static constexpr float32 kDefaultFitSlackRatio = 0.1f;

        float2  _frameMin{};        ///< 화면 영역 왼쪽 위(픽셀)
        float2  _frameSize{ 1.0f }; ///< 화면 영역 크기(픽셀)
        float32 _timeMin{ 0.0f };   ///< 왼쪽 끝 시간
        float32 _timeMax{ 1.0f };   ///< 오른쪽 끝 시간
        float32 _valueMin{ 0.0f };  ///< 아래 끝 값
        float32 _valueMax{ 1.0f };  ///< 위 끝 값

        /** @brief 커브 좌표 → 화면 좌표입니다. */
        float2 toScreen( float32 time, float32 value ) const;
        /** @brief 화면 좌표 → 커브 좌표입니다. */
        void toCurve( const float2& screen, float32& outTime, float32& outValue ) const;
        /** @brief 키와 곡선이 모두 보이게 범위를 맞춥니다(가장자리에 @p paddingRatio 만큼 여유). 키가 없으면 [0,1] × [0,1] 입니다. */
        void fitToCurve( const FloatCurve& curve, float32 paddingRatio = kDefaultFitSlackRatio );
        /** @brief 화면 점 @p screen 에서 @p radius 픽셀 안의 가장 가까운 키입니다. 없으면 `constant::invalid_index::kUint32` 입니다. */
        uint32 findKeyAt( const FloatCurve& curve, const float2& screen, float32 radius ) const;
        /** @brief 키 접선 손잡이의 화면 위치입니다. 키에서 접선 방향으로 화면 길이 @p lengthPixels 떨어진 점이다. @p bLeave 면 나가는 쪽(오른쪽)입니다. */
        float2 computeTangentHandle( const FloatCurveKey& key, bool bLeave, float32 lengthPixels ) const;
        /** @brief 손잡이를 화면 점 @p handle 로 끌었을 때의 기울기(값/시간)입니다. 손잡이가 키와 같은 세로줄이면 기울기를 크게 잡는다. */
        float32 computeTangentFromHandle( const FloatCurveKey& key, const float2& handle ) const;
        /** @brief 화면 점 @p screen 을 고정한 채 @p factor 배로 확대합니다(1 보다 크면 가까이). 축마다 폭은 `[kMinSpan, kMaxSpan]` 안에 묶인다. */
        void zoomAt( const float2& screen, float32 factor );
        /** @brief 화면 픽셀 @p delta 만큼 보이는 범위를 옮깁니다(끈 방향으로 내용이 따라온다). */
        void pan( const float2& delta );

        /** @brief 키 @p index 의 시각을 이웃 키 사이로 묶습니다 — 순서가 뒤집히지 않습니다. */
        static float32 clampKeyTime( const FloatCurve& curve, uint32 index, float32 time );
        /** @brief 범위 @p span 을 @p pixels 픽셀에 그릴 때 줄 사이가 @p minPixels 이상인 1 · 2 · 5 × 10^n 간격입니다. */
        static float32 computeGridStep( float32 span, float32 pixels, float32 minPixels );
        /**
         * @brief [@p rangeMin, @p rangeMax] 안의 눈금 값(@p step 의 정수배)을 작은 것부터 @p outListTick 에 담습니다. 많아도 `kMaxGridTickCount` 개입니다.
         * @details 눈금 번호는 int64, 값은 float64 로 센다. 깊이 확대한 큰 시각에서 int32 번호는 넘치고 float32 번호는 1 을 더해도 그대로라 반복이 끝나지 않는다.
         */
        static void collectGridTicks( float32 rangeMin, float32 rangeMax, float32 step, vector<float32>& outListTick );

        static constexpr float32 kMinSpan          = MathUtil::kLooseEpsilon; ///< 축 폭의 하한(0 으로 무너지지 않게)
        static constexpr float32 kMaxSpan          = 1e6f;                    ///< 축 폭의 상한(휠 축소를 거듭해도 float32 로 셀 수 있는 폭)
        static constexpr uint32  kMaxGridTickCount = 1024;                    ///< 한 축에 그리는 눈금 수의 상한
        /** @brief 이징 곡선 @p easing 을 (0,0)→(1,1) 두 키 Eased 커브로 만듭니다(미리보기용. `Back` · `Elastic` 의 넘침은 `fitToCurve` 가 담습니다). */
        static FloatCurve makeEasingPreview( BlendCurve easing );

    private:
        /**
         * @brief @p curve 가 지나는 값의 최소 · 최대입니다(키 값에 64 개 표본을 더해 키 사이 곡선의 넘침까지 담는다). 키가 없으면 false 입니다.
         * @details 화면 맞추기(`fitToCurve`)만 쓰는 계산이라 런타임 `FloatCurve` 가 아니라 여기 둔다(언리얼도 커브 화면 범위는 `FCurveEditor` 쪽이 센다).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool tryComputeValueRange( const FloatCurve& curve, float32& outMin, float32& outMax );
    };
} // namespace sw::editor
