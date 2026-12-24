/**
 * @file CameraWindowView.h
 * @brief 눈이 사각형 창 하나를 화면 가득 보는 캡처 카메라의 자세 · 렌즈입니다. 평면 거울과 링크 너머 화면이 같이 씁니다.
 * @details 비스듬한 근평면 행렬 대신 카메라를 창에 수직으로 세우고 렌즈 시프트로 창을 맞춥니다 — 근평면이 곧 창 평면이라 투영 행렬을 따로 만들지 않고
 *          눈과 창 사이의 것이 잘립니다(유니티 `CalculateObliqueMatrix` 를 쓰지 않고 같은 결과를 냅니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    class CameraComponent;
    struct CameraRenderOutput;

    /** @brief 창 하나를 채우는 카메라 자세 · 렌즈입니다. */
    struct SW_API CameraWindowView
    {
        static constexpr float32 kMinEyeDistance    = 0.01f; ///< 눈이 창에 이보다 가깝거나 지나쳤으면 그리지 않는다(m)
        static constexpr float32 kMaxAspectMismatch = 0.02f; ///< 창과 렌더 텍스처의 가로세로 비가 이만큼까지 달라도 된다(비율)

        float3     _eye{};                 ///< 카메라 자리
        quaternion _rotation{};            ///< 창에 수직으로, 창 너머를 향한다
        float2     _lensShift{};           ///< 창이 비스듬히 보일 때 투영 중심을 옮기는 값(`CameraComponent::setLensShift`)
        float32    _fovY{ 0.0f };          ///< 수직 시야각(라디안)
        float32    _aspect{ 1.0f };        ///< 창의 가로 / 세로
        float32    _planeDistance{ 0.0f }; ///< 눈에서 창 평면까지의 거리

        /**
         * @brief 눈 @p eye 에서 창을 보는 카메라를 구합니다(순수 함수).
         * @param center  창의 가운데
         * @param forward 창의 법선 중 눈에서 창 너머를 향하는 쪽(정규화)
         * @param up      창의 위 방향(정규화, @p forward 에 수직)
         * @return 눈이 창 평면에 붙었거나 지나쳤거나, 창 크기가 0 이면 값이 없다
         */
        static optional<CameraWindowView> make( const float3& eye, const float3& center, const float3& forward, const float3& up, float32 width, float32 height );

        /** @brief 렌더 텍스처 @p output 의 가로세로 비가 창과 맞으면 true 입니다. */
        bool isMatchingTexture( const CameraRenderOutput& output ) const;
        /** @brief 캡처 카메라 @p camera(루트 오브젝트)를 놓습니다. 시야각이 카메라 범위 밖이면 지난 자세를 둡니다. @p viewDistance 는 창 너머로 보는 거리입니다. */
        void apply( CameraComponent& camera, float32 viewDistance ) const;
    };
} // namespace sw
