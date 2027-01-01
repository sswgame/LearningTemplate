/**
 * @file MeshImpostorBaker.h
 * @brief 메시를 위쪽 반구의 여러 방향에서 찍어 팔면체 임포스터의 아틀라스 두 장(알베도, 노멀 · 깊이)과 그 밉을 굽습니다. 서술과 그리기는 런타임 `MeshImpostor` 다.
 * @details 에디터의 모델 임포트(`ModelImporter`)만 부르는 굽기 단계라 에디터에 둔다. CPU 래스터라 GPU 없이 어느 기계에서나 같은 바이트가 나온다.
 *          방향 사상 · 깊이 칸(`impostor_packing.h`)과 프레임 축(`impostor_math.hlsli`)은 셰이더(`impostor.hlsl`)와 같은 파일을 컴파일한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    struct MeshAssetData;
    struct MeshImpostor;
    template <typename TStage>
    class BakeStepKey; // Engine/Data/Asset/BakeStepList.h
} // namespace sw

namespace sw::editor
{
    /**
     * @struct MeshImpostorBaker
     * @brief 임포스터 굽기 단계이고, 구운 아틀라스 두 장을 듭니다(한 변 `_size` 텍셀, RGBA8 행 우선). 프레임 (x, y) 는 (x × 해상도, y × 해상도) 에서 시작하는 칸이다.
     * @details 알베도는 sRGB rgb + 덮임 a(0 빈 곳 · 255 표면), 노멀 · 깊이는 메시 공간 노멀 × 0.5 + 0.5 의 rgb + 깊이 a(0 이 카메라 쪽 구 끝, 255 가 먼 끝).
     *          빈 텍셀의 rgb 는 이웃 표면 값으로 채운다(밉 · 쌍선형이 검은 테두리를 끌어오지 않게). 노멀 밉은 정규화하지 않은 평균이라 길이가 잎 노멀의 갈림을 나른다.
     */
    struct SW_EDITOR_API MeshImpostorBaker
    {
        /**
         * @struct Surface
         * @brief 임포스터 굽기(`bake`)가 읽는 구간 하나의 표면입니다(구간 순서는 `MeshAssetData::_listSection`, 구간이 없으면 하나). 알베도 = 텍스처 × 기본 색 × 정점 색입니다.
         */
        struct Surface
        {
            float4        _baseColor{ 1.0f, 1.0f, 1.0f, 1.0f }; ///< 선형 색
            vector<uint8> _listTexel{};                         ///< sRGB RGBA8 텍셀(행 우선, 위 행부터). 비면 텍스처 없이 기본 색 × 정점 색이다
            uint32        _width{ 0 };
            uint32        _height{ 0 };
            float32       _alphaCutoff{ 0.0f }; ///< 0 보다 크면 알파가 이보다 작은 픽셀을 굽지 않는다(잎 카드)
        };

        /** @brief 굽기 식의 판입니다. 임포스터 규칙이 있는 모델의 원본 해시에만 섞인다(`BakeStepList::mixVersions`). */
        static constexpr uint32 kBakeVersion = 0;

        uint32        _size{ 0 };
        vector<uint8> _listAlbedo{};
        vector<uint8> _listNormalDepth{};

        /**
         * @brief @p data 의 LOD 0 을 프레임 N × N 으로 굽습니다(깊이 시험, 표면 알파 컷오프). 경계 구는 정점 상자 중심과 그 중심에서 가장 먼 정점이다.
         * @param key 임포터의 굽기 단계 목록이 만든 키입니다(`BakeStepList::makeKey`). 판을 원본 해시에 섞는 목록 밖에서는 부를 수 없다.
         * @param listSurface 구간마다 표면 하나(구간이 없으면 하나). 수가 맞지 않으면 오류다.
         * @return 칸 범위가 틀렸거나(`MeshImpostor::isValid`) 정점 · 인덱스가 없거나 표면 수가 맞지 않으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool bake( const BakeStepKey<MeshImpostorBaker>& key, const MeshAssetData& data, const vector<Surface>& listSurface, uint32 framesPerAxis, uint32 frameResolution, MeshImpostor& outImpostor );
        /**
         * @brief 임포스터 @p impostor 의 아틀라스 한 장의 RGBA8 밉 사슬입니다(밉 0 부터 프레임 한 변이 4 텍셀이 될 때까지, 밉마다 한 변이 절반). @p bAlbedo 가 true 면 알베도, false 면 노멀 · 깊이다.
         * @details 아틀라스 DDS 와 쿠킹 변형(ASTC · ETC2)이 같은 밉을 쓴다(`ModelImporter`). 이웃 프레임이 섞이지 않게 밉은 프레임 안에서만 줄인다. 일반 밉 필터로 다시 만들면 작은 밉에서 이웃 프레임이 섞인다.
         * @return 칸이 범위 밖이거나 아틀라스 크기가 맞지 않으면 빈 목록입니다.
         */
        [[nodiscard]] vector<vector<uint8>> makeAtlasMipChain( const MeshImpostor& impostor, bool bAlbedo ) const;
    };
} // namespace sw::editor
