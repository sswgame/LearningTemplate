/**
 * @file MeshImpostor.h
 * @brief 메시의 팔면체 임포스터입니다 — `.mesh` 가 싣는 서술, 쿠킹의 아틀라스 굽기, 그릴 때의 카드 · 머티리얼 값.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MeshAssetData;
    template <typename TStage>
    class BakeStepKey; // Engine/Data/Asset/BakeStepList.h

    class MaterialInstance;
    class Mesh;

    /**
     * @struct MeshImpostor
     * @brief 메시의 팔면체 임포스터(octahedral impostor) 한 벌의 서술입니다(`.mesh` 의 `IMPO` 덩어리). 메시를 위쪽 반구의 여러 방향에서 직교로 찍은 그림(알베도 · 노멀 · 깊이)을
     *        아틀라스에 두고, 먼 거리에서는 카메라를 보는 쿼드 하나에 시선에 가까운 세 프레임을 섞어 그린다. 메시 LOD 사슬의 마지막 단계다(`FoliageComponent` 가 먼 셀에서 바꿔 그린다).
     * @details 방향은 위쪽 반구 팔면체 사상으로 [0, 1]² 에 펴고, 프레임 N × N 은 그 격자의 꼭짓점(uv = i / (N - 1))이다. 시선 방향이 든 격자 칸의 삼각형 하나(꼭짓점 셋)와
     *          무게 중심 좌표가 섞는 세 프레임과 무게다(Ryan Brucks 의 octahedral impostor 공개 설명 · 언리얼 Impostor Baker 문서와 같은 방식, 클린룸).
     *          굽기는 쿠킹(모델 임포트, `ModelImporter`)이 CPU 래스터로 한다(`bake`). 아틀라스 텍스처는 메시 옆 폴더의 DDS 두 장이다.
     *          사상 · 프레임 축 · 고르기 식은 셰이더(`impostor.hlsl`)와 같은 파일 `impostor_math.hlsli` 를 컴파일한다.
     */
    REFLECT( DevReflect )
    struct SW_API MeshImpostor
    {
        REFLECT_BODY( DevReflect );
        /**
         * @struct Surface
         * @brief 임포스터 굽기(`MeshImpostor::bake`)가 읽는 구간 하나의 표면입니다(구간 순서는 `MeshAssetData::_listSection`, 구간이 없으면 하나). 알베도 = 텍스처 × 기본 색 × 정점 색입니다.
         */
        struct Surface
        {
            float4        _baseColor{ 1.0f, 1.0f, 1.0f, 1.0f }; ///< 선형 색
            vector<uint8> _listTexel{};                         ///< sRGB RGBA8 텍셀(행 우선, 위 행부터). 비면 텍스처 없이 기본 색 × 정점 색이다
            uint32        _width{ 0 };
            uint32        _height{ 0 };
            float32       _alphaCutoff{ 0.0f }; ///< 0 보다 크면 알파가 이보다 작은 픽셀을 굽지 않는다(잎 카드)
        };

        /**
         * @struct Atlas
         * @brief 구운 아틀라스 두 장입니다(한 변 `_size` 텍셀, RGBA8 행 우선). 프레임 (x, y) 는 (x × 해상도, y × 해상도) 에서 시작하는 칸이다.
         * @details 알베도는 sRGB rgb + 덮임 a(0 빈 곳 · 255 표면), 노멀 · 깊이는 메시 공간 노멀 × 0.5 + 0.5 의 rgb + 깊이 a(0 이 카메라 쪽 구 끝, 255 가 먼 끝).
         *          빈 텍셀의 rgb 는 이웃 표면 값으로 채운다(밉 · 쌍선형이 검은 테두리를 끌어오지 않게). 노멀 밉은 정규화하지 않은 평균이라 길이가 잎 노멀의 갈림을 나른다.
         */
        struct Atlas
        {
            uint32        _size{ 0 };
            vector<uint8> _listAlbedo{};
            vector<uint8> _listNormalDepth{};
        };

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
        /** @brief 밉 사슬을 멈추는 프레임 한 변입니다(더 작으면 이웃 프레임이 섞인다). */
        static constexpr uint32 kMinMipFrameResolution = 4;
        /** @brief 굽기 식의 판입니다. 임포스터 규칙이 있는 모델의 원본 해시에만 섞인다(`BakeStepList::mixVersions`). */
        static constexpr uint32 kBakeVersion = 0;

        /** @brief 칸이 위 범위(짝수 프레임 수 · 2 의 거듭제곱 해상도 · 아틀라스 상한 · 양의 반지름) 안이면 true 입니다. */
        [[nodiscard]] bool isValid() const;

        /** @brief 방향(@p direction, y 가 위, 아래 반구는 수평으로 누른다)을 위쪽 반구 팔면체 사상으로 [0, 1]² 에 폅니다. */
        [[nodiscard]] static float2 encodeHemisphereOctahedral( const float3& direction );
        /**
         * @brief 프레임 방향(물체에서 카메라 쪽)의 그림 축입니다. 오른쪽 = normalize( (0, 1, 0) × 방향 ), 위 = 방향 × 오른쪽. 방향이 거의 수직이면 오른쪽은 +X 다.
         * @details 굽기의 픽셀 (x, y) 는 중심 + 오른쪽 × sx × 반지름 + 위 × sy × 반지름(sx · sy 는 [-1, 1], y 는 위가 +)이고, 셰이더가 같은 축으로 UV 를 낸다.
         */
        static void makeFrameBasis( const float3& direction, float3& outRight, float3& outUp );

        /** @brief 시선에 가까운 세 프레임과 무게입니다(무게 합 1). */
        struct FrameBlend
        {
            uint32  _arrFrameX[3]{};
            uint32  _arrFrameY[3]{};
            float32 _arrWeight[3]{};
        };
        /**
         * @brief 메시 공간 시선 방향(물체에서 카메라 쪽) @p localViewDirection 에 섞을 세 프레임입니다. 방향이 든 격자 칸을 대각선으로 나눈 삼각형의 꼭짓점 셋과 무게 중심 좌표다.
         * @details 방향이 프레임 방향과 같으면 그 프레임의 무게가 1 이다.         */
        [[nodiscard]] FrameBlend selectFrames( const float3& localViewDirection ) const;

        /**
         * @brief @p data 의 LOD 0 을 프레임 N × N 으로 굽습니다(CPU 래스터, 깊이 시험, 표면 알파 컷오프). 경계 구는 정점 상자 중심과 그 중심에서 가장 먼 정점이다.
         * @param key 임포터의 굽기 단계 목록이 만든 키입니다(`BakeStepList::makeKey`). 판을 원본 해시에 섞는 목록 밖에서는 부를 수 없다.
         * @param listSurface 구간마다 표면 하나(구간이 없으면 하나). 수가 맞지 않으면 오류다.
         * @return 칸 범위가 틀렸거나 정점 · 인덱스가 없거나 표면 수가 맞지 않으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool bake( const BakeStepKey<MeshImpostor>& key, const MeshAssetData& data, const vector<Surface>& listSurface, uint32 framesPerAxis, uint32 frameResolution, MeshImpostor& outImpostor,
                                        Atlas& outAtlas );
        /**
         * @brief 아틀라스를 밉 사슬이 든 DDS 두 장으로 씁니다(알베도 `R8G8B8A8_UNORM_SRGB`, 노멀 · 깊이 `R8G8B8A8_UNORM`). 밉은 프레임 안에서만 줄인다(이웃 프레임이 섞이지 않게).
         * @return 쓰기에 실패하면 false 입니다.
         */
        [[nodiscard]] bool writeAtlasTextures( const Atlas& atlas, const AbsolutePath& albedoPath, const AbsolutePath& normalDepthPath ) const;
        /**
         * @brief 아틀라스 한 장의 RGBA8 밉 사슬입니다(밉 0 부터 `getMipCount` 장, 밉마다 한 변이 절반). @p bAlbedo 가 true 면 알베도, false 면 노멀 · 깊이다.
         * @details `writeAtlasTextures` 와 쿠킹 변형(ASTC · ETC2, `ModelImporter`)이 같은 밉을 인코딩한다. 일반 밉 필터로 다시 만들면 작은 밉에서 이웃 프레임이 섞인다.
         * @return 칸이 범위 밖이거나 아틀라스 크기가 맞지 않으면 빈 목록입니다.
         */
        [[nodiscard]] vector<vector<uint8>> makeAtlasMipChain( const Atlas& atlas, bool bAlbedo ) const;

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

    private:
        /** @brief 아틀라스 한 변 텍셀 수입니다. */
        FUNCTION( TestCallable )
        uint32 getAtlasSize() const { return _framesPerAxis * _frameResolution; }
        /** @brief 아틀라스 밉 수입니다(프레임 한 변이 `kMinMipFrameResolution` 이 될 때까지). */
        FUNCTION( TestCallable )
        uint32 getMipCount() const;
        /** @brief 프레임 (@p frameX, @p frameY) 의 방향입니다(격자 꼭짓점 uv = 번호 / (N - 1)). */
        [[nodiscard]] FUNCTION( TestCallable )
        float3 computeFrameDirection( uint32 frameX, uint32 frameY ) const;
        /** @brief `encodeHemisphereOctahedral` 의 역입니다(단위 벡터). */
        [[nodiscard]] FUNCTION( TestCallable )
        static float3 decodeHemisphereOctahedral( const float2& uv );
    };
} // namespace sw
