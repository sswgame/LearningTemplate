/**
 * @file MeshImpostor.h
 * @brief 메시의 팔면체 임포스터입니다 — `.mesh` 가 싣는 서술과 그릴 때의 카드 · 머티리얼 값.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class MaterialInstance;
    class Mesh;

    /**
     * @struct MeshImpostor
     * @brief 메시의 팔면체 임포스터(octahedral impostor) 한 벌의 서술입니다(`.mesh` 의 `IMPO` 덩어리). 메시를 위쪽 반구의 여러 방향에서 직교로 찍은 그림(알베도 · 노멀 · 깊이)을
     *        아틀라스에 두고, 먼 거리에서는 카메라를 보는 쿼드 하나에 시선에 가까운 세 프레임을 섞어 그린다. 메시 LOD 사슬의 마지막 단계다(`FoliageComponent` 가 먼 셀에서 바꿔 그린다).
     * @details 방향은 위쪽 반구 팔면체 사상으로 [0, 1]² 에 펴고, 프레임 N × N 은 그 격자의 꼭짓점(uv = i / (N - 1))이다. 시선 방향이 든 격자 칸의 삼각형 하나(꼭짓점 셋)와
     *          무게 중심 좌표가 섞는 세 프레임과 무게다(Ryan Brucks 의 octahedral impostor 공개 설명 · 언리얼 Impostor Baker 문서와 같은 방식, 클린룸).
     *          굽기는 모델 임포트(에디터 `MeshImpostorBaker`)가 하고 런타임은 구운 것만 읽는다. 아틀라스 텍스처는 메시 옆 폴더의 DDS 두 장이다.
     *          사상(`impostor_packing.h`)과 프레임 축 · 고르기 식(`impostor_math.hlsli`)은 셰이더(`impostor.hlsl`)와 굽기가 함께 컴파일한다.
     */
    struct SW_API MeshImpostor
    {
        uint32  _framesPerAxis{ 0 };   ///< 한 축 프레임 수(짝수 — 꼭대기 바로 위 프레임이 없어 프레임 축이 늘 정해진다). 0 이면 임포스터가 없다
        uint32  _frameResolution{ 0 }; ///< 프레임 한 변 텍셀 수(2 의 거듭제곱)
        float3  _center{};             ///< 메시 공간 경계 구 중심(`Mesh::getLocalBoundsCenter` 와 같은 상자 중심)
        float32 _radius{ 0.0f };       ///< 경계 구 반지름(쿼드 반 변)

        /** @brief 한 축 프레임 수의 범위입니다. */
        static constexpr uint32 kMinFramesPerAxis = 4;
        static constexpr uint32 kMaxFramesPerAxis = 32;
        /** @brief 프레임 해상도의 범위입니다. */
        static constexpr uint32 kMinFrameResolution = 16;
        static constexpr uint32 kMaxFrameResolution = 512;
        /** @brief 아틀라스 한 변의 상한입니다(모바일 · 웹 텍스처 하한과 CPU 굽기 메모리). */
        static constexpr uint32 kMaxAtlasSize = 4096;

        /** @brief 칸이 위 범위(짝수 프레임 수 · 2 의 거듭제곱 해상도 · 아틀라스 상한 · 양의 반지름) 안이면 true 입니다. */
        [[nodiscard]] bool isValid() const;
        /** @brief 아틀라스 한 변 텍셀 수입니다. */
        uint32 getAtlasSize() const { return _framesPerAxis * _frameResolution; }

        /** @brief 메시 경로 @p meshPath(`<폴더>/<이름>.mesh`)의 알베도 아틀라스 경로입니다(`<폴더>/<이름>/<이름>.impostor_albedo.dds` — 임포트 옆 폴더). */
        static string makeAlbedoPath( string_view meshPath );
        /** @brief 노멀 · 깊이 아틀라스 경로입니다(`<폴더>/<이름>/<이름>.impostor_normal.dds`). */
        static string makeNormalDepthPath( string_view meshPath );

        /**
         * @brief 그릴 때 쓰는 카드 메시를 만듭니다. 꼭짓점 넷은 경계 구 상자의 모서리라 컬링 상자가 구를 덮는다 — 셰이더(impostor.hlsl)는 x · y 부호만 읽고 판을 카메라로 세운다.
         * @details 메시마다 하나다(구 중심 · 반지름이 메시마다 다르다). 절차 메시라 원본 파일이 없어 CPU 정점을 쥔다(`MeshCPUAccess::Keep`). 지오메트리를 못 만들면 nullptr 입니다.
         */
        [[nodiscard]] shared_ptr<Mesh> createCard() const;
        /** @brief 임포스터 머티리얼 인스턴스 @p material 에 경계 구 · 프레임 격자 · 곱할 색(선형) · 메시 @p meshPath 의 아틀라스 두 장을 싣습니다. */
        void applyMaterialParameters( MaterialInstance& material, string_view meshPath, const float4& linearTint ) const;
        /**
         * @brief 화면 크기 @p screenSize(`LODView::computeScreenSize`)로 임포스터를 그릴지 고릅니다(언리얼 · 유니티의 화면 크기 LOD).
         * @details @p threshold 보다 작으면 임포스터다. 메시로 돌아오려면 `threshold * (1 + hysteresis)` 를 넘어야 한다. 화면 크기 0(절두체 밖)은 지금 상태를 둔다 —
         *          화면 밖에서 바꾸면 그림자만 모양이 바뀐다. @p threshold 가 0 이하면 끈 것이다.
         */
        [[nodiscard]] static bool selectByScreenSize( bool bShowingImpostor, float32 screenSize, float32 threshold, float32 hysteresis );
    };
} // namespace sw
