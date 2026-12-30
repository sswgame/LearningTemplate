/**
 * @file FrameViewSkyCache.h
 * @brief 뷰 하나가 다시 읽는 하늘 결과(대기 LUT 넷 · 먼 구름 맵)의 구운 값입니다. 읽는 값이 그대로면 굽는 패스를 기록하지 않고 첨부에 남은 내용을 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    class Duration;
    struct FrameSkyState;
    enum class RenderPassCacheInputs : uint8;

    /**
     * @struct SkyLUTInputs
     * @brief 대기 LUT 넷(sky.hlsl)이 읽는 프레임 값입니다. 지난번 구운 값과 같으면 LUT 를 다시 굽지 않는다(`FrameViewResources::applyViewPassSelection`).
     * @details 전달률 · 다중 산란은 대기 칸(`_arrAtmosphere`)만, 하늘 보기는 해 방향까지, 공중 원근은 뷰-투영까지 읽는다.
     *          언리얼은 네 LUT 를 프레임마다 굽는다(`RenderSkyAtmosphereLookUpTables`). 여기서는 값이 그대로인 프레임을 건너뛴다(모바일 타일 GPU 의 패스 수 · 대역폭).
     */
    struct SkyLUTInputs
    {
        float4 _arrAtmosphere[4]{}; ///< 레일리 · 미 · 기하 · 땅 색(`FrameSkyState` 의 g_SkyAtmosphere* · g_SkyGround)
        float4 _toLight{};          ///< 키 라이트가 나아가는 방향(xyz, w 는 0 — 세기는 LUT 가 읽지 않는다)
    };

    /**
     * @struct CloudFarInputs
     * @brief 먼 구름 맵(volumetric_clouds.hlsl 의 `SW_PASS_CLOUD_FAR_BAKE`)이 읽는 프레임 값입니다. 지난번 구운 값과 같으면 맵을 다시 굽지 않는다.
     * @details 시선 · 카메라 · 기록 비율 · 지터는 읽지 않는다(층이 카메라를 따라온다). 바람은 흘린 거리를 맵 텍셀 폭의 칸 번호로 바꿔 담아, 칸이 바뀔 때만 다시 굽는다.
     */
    struct CloudFarInputs
    {
        /// @brief 값이 바뀌면 맵을 이 수의 열 묶음으로 나눠 한 프레임에 하나씩 굽는다(언리얼 실시간 스카이 캡처의 시간 분할). 맵이 없던 프레임은 통째로 굽는다.
        static constexpr uint32 kColumnSliceCount = 8;

        float4 _shape{};           ///< g_SkyCloudShape
        float4 _wind{};            ///< g_SkyCloudWind
        float4 _color{};           ///< g_SkyCloudColor
        float4 _volume{};          ///< g_SkyCloudVolume(z 기록 비율은 0 — 맵이 읽지 않는다)
        float4 _sun{};             ///< g_SkyCloudSun
        float4 _ambient{};         ///< g_SkyCloudAmbient
        float4 _ground{};          ///< g_SkyCloudGround
        float4 _keyLightColor{};   ///< g_KeyLightColor
        float4 _keyLight{};        ///< g_KeyLightDirIntensity
        float4 _windStepAndMode{}; ///< x 바람이 흘린 칸 번호, y 대기 모드 값(g_SkyAtmosphereRayleigh.w), zw 0

        /**
         * @brief 이 프레임의 값을 모읍니다. @p materialClock 은 셰이더의 `g_SwMaterialTime` 과 같은 머티리얼 시계입니다.
         * @param mapWidth 파이프라인 XML 이 정한 맵 첨부의 폭입니다(방위 텍셀 하나의 폭이 바람의 다시 굽기 칸이다). 맵이 없는 파이프라인은 0 입니다.
         */
        [[nodiscard]] static SW_API CloudFarInputs make( const FrameSkyState& sky, const float4& keyLightColor, const float4& keyLight, Duration materialClock, uint32 mapWidth );
    };

    /**
     * @struct FrameViewSkyCache
     * @brief 뷰가 마지막으로 구운 하늘 값과, 파이프라인 패스마다 그 값으로 구운 출력이 첨부에 남았는지입니다. 패스 고르기(`FrameViewResources::applyViewPassSelection`)가 묻고 적는다.
     */
    struct FrameViewSkyCache
    {
        /// @brief 남은 출력을 다시 읽는 패스(`RenderPassTypeInfo::getCacheInputs`)의 출력이 첨부에 남았으면 1 인 표입니다(칸 = 파이프라인 패스 번호).
        ///        풀을 새로 만들거나 패스가 한 프레임이라도 빠지면 그 칸이 내린다. 나눠 쓰는 풀(추가 뷰)은 늘 0 이다.
        vector<uint8> _listPassValid;
        SkyLUTInputs  _skyLUTInputs{}; ///< 대기 LUT 를 마지막으로 구운 값
        float4x4      _skyLUTViewProj{};
        /// @brief 먼 구름 맵을 마지막으로 구운 값입니다(`_listPassValid` 와 함께 본다).
        CloudFarInputs _cloudFarInputs{};
        /// @brief 이번 프레임에 구울 열 묶음입니다. `CloudFarInputs::kColumnSliceCount` 면 통째로 굽는다.
        uint32 _cloudFarDrawSlice{ CloudFarInputs::kColumnSliceCount };
        /// @brief 다음에 구울 열 묶음(돌려 가며 굽는다)과, 값이 바뀐 뒤 아직 굽지 않은 묶음 수입니다.
        uint32 _cloudFarSliceCursor{ 0 };
        uint32 _cloudFarPendingSlices{ 0 };

        /**
         * @brief 지난번 구운 값과 같은 프레임 값의 가장 넓은 묶음입니다(`RenderPassCacheInputs` 차례). 이 값 이하를 읽는 패스는 남은 출력을 그대로 읽어도 된다.
         * @details 값은 비트 그대로 견준다(0.0 과 -0.0 이 다르면 한 번 더 구울 뿐이다).
         */
        [[nodiscard]] RenderPassCacheInputs findUnchangedInputs( const SkyLUTInputs& inputs, const float4x4& viewProj ) const;
        /** @brief 이번 프레임의 먼 구름 값 @p inputs 가 구운 값과 다르면 모든 열 묶음을 다시 굽게 합니다. */
        void markCloudFarChange( const CloudFarInputs& inputs );
        /**
         * @brief 이번 프레임에 먼 구름 맵의 어디를 구울지 정합니다. 맵이 없던 프레임(처음 · 패스가 빠졌다 돌아온 뒤)은 통째로, 그 뒤 값이 바뀌면 열 묶음을 돌려 가며 하나씩 굽는다.
         * @details 값이 프레임마다 바뀌어도(시간대 변화) 처음 묶음부터 다시 시작하지 않아 모든 열이 차례로 갱신된다.
         */
        void selectCloudFarSlice( bool bHadMap );
        /** @brief 이번 프레임의 값을 구운 값으로 적습니다. 고르기가 끝난 뒤 부릅니다. */
        void rememberInputs( const SkyLUTInputs& skyLUTInputs, const float4x4& viewProj, const CloudFarInputs& cloudFarInputs );
    };
} // namespace sw
