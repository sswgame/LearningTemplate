/**
 * @file MeshVertex.h
 * @brief CPU 쪽 메시 정점(`MeshVertex` · 스킨 영향 `MeshSkinVertex` — 임포트 · 지형 · 파괴 · 천 · 물이 짓는 기하)입니다. RHI 형식을 모르는 값 헤더라 게임이 보는 메시 · 파괴 · 물 헤더가 RHI 헤더 없이 쓴다.
 * @details GPU 정점 스트림으로 옮기고 거는 일은 `RHIMeshVertexStreams` 다(언리얼 `FStaticMeshBuildVertex` 와 정점 버퍼 선언이 나뉜 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "shared/binding/binding_slots.hlsli"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @struct MeshVertex
     * @brief CPU 쪽 메시 정점 하나입니다(임포트 · 지형 · 파괴 · 천 등 기하 처리가 쓰는 형식). 위치, 노멀, UV, 색, 탄젠트를 가집니다.
     * @details GPU 에는 이 모양 그대로 올리지 않는다 — 올릴 때 위치 스트림과 속성 스트림으로 나누고 메시의 정점 형식(`MeshVertexFormat`)으로
     *          바꾼다(`RHIMeshVertexStreams`). 언리얼의 빌드 정점(`FStaticMeshBuildVertex`)과 GPU 정점 버퍼의 관계와 같다.
     */
    struct SW_API MeshVertex
    {
        /** @brief 이음매 변 묶음의 비트 수와 모두 켠 값입니다(`getSeamEdgeMask`). */
        static constexpr uint32 kSeamEdgeGroupCount = 6;
        static constexpr uint32 kSeamEdgeMaskAll    = ( 1u << kSeamEdgeGroupCount ) - 1u;
        /** @brief 이음매 정점의 탄젠트 w 크기는 (1 + 변 묶음) / 이 값입니다 — GPU 스트림의 snorm8 에서 정확히 왕복한다(셰이더 짝은 common.hlsli `kSeamCodeScale`). */
        static constexpr float32 kSeamCodeScale = SW_SEAM_CODE_SCALE;
        /** @brief 탄젠트 w 의 크기가 이보다 작으면(0 은 아니다) 이음매 정점입니다(가장 큰 이음매 크기 64/127 과 1 사이 — 셰이더 짝은 common.hlsli `kSeamTangentThreshold`). */
        static constexpr float32 kSeamTangentThreshold = SW_SEAM_TANGENT_THRESHOLD;

        /** @brief 이음매 정점의 탄젠트 w 입니다. 부호는 @p handedness 의 것, 크기는 변 묶음 @p edgeMask 입니다. */
        [[nodiscard]] static constexpr float32 makeSeamTangentW( float32 handedness, uint32 edgeMask )
        {
            const float32 magnitude = static_cast<float32>( 1u + ( edgeMask & kSeamEdgeMaskAll ) ) / kSeamCodeScale;
            return handedness < 0.0f ? -magnitude : magnitude;
        }

        float32 _arrPosition[3]; ///< 정점 위치 (X, Y, Z)
        /**
         * @brief 정점 노멀 (X, Y, Z)입니다. 정규화되어 있어야 합니다.
         * @details 주의: 셰이더에서 위치로 노멀을 만들어 내지 않는다. 원점 중심 박스형 도형에만 맞아서 평면, 구, 원뿔이
         *          조용히 틀린 빛을 받는다(`y = 0` 바닥 평면이 옆을 보는 것처럼 칠해진다).
         */
        float32 _arrNormal[3];
        /**
         * @brief 텍스처 좌표 (U, V)입니다.
         * @details 노멀과 같은 함정이 있다. 위치로 만들어 내면(`xy * 0.5 + 0.5`) 원점 중심 단위 도형이 아닐 때 알베도가
         *          엉뚱하게 붙고 옆면과 뚜껑이 같은 위치를 읽는다. 도형 생성기가 면마다 UV 를 펼쳐 준다.
         */
        float32 _arrUV[2];
        float32 _arrColor[4]; ///< 정점 색상 (R, G, B, A)
        /**
         * @brief 탄젠트 (X, Y, Z)와 바이탄젠트 부호(W 의 부호)입니다. 노멀 맵이 탄젠트 공간을 세울 때 씁니다(glTF · MikkTSpace 규약 — 바이탄젠트 = cross( N, T ) × W).
         * @details 위치 · 노멀 · UV 에서 나오는 값이라 손으로 채우지 않는다. `Mesh::setVertices` 가 `MeshTangentBuilder::computeTangents` 로 구하고,
         *          `.mesh` 는 임포트 때 구한 값을 싣는다(`Mesh::setGeometryWithTangents`). 노멀과 같은 함정 — 셰이더가 다른 값에서 지어내지 않는다.
         *          W 의 크기는 이음매 표시다 — 이음매 정점(같은 위치에 노멀이나 UV 가 다른 정점이 있거나 이음매 변의 끝)이면 `makeSeamTangentW`, 아니면 1 이다. 부호만 손잡이이므로 읽는 쪽은 부호로만 쓴다.
         *          변 묶음은 변이 이음매인지 두 끝점만으로 가르게 하는 비트다(`MeshTangentBuilder::refineSeamEdges`). 고르지 않은 메시(런타임 생성)는 모든 비트라 두 끝이 이음매인 변을 모두 이음매로 본다.
         *          변위(material_displacement.hlsli)가 이음매에서 높이를 눌러 틈을 막는다.
         */
        float32 _arrTangent[4];

        /**
         * @brief 위치 · 노멀 · UV · 색으로 정점을 짓습니다. 탄젠트는 0 이다 — `Mesh::setVertices` 가 위치 · 노멀 · UV 로 구한다.
         * @details 정점을 짓는 쪽(도형 · 지형 · 천 · 파괴 · 임포트)이 칸을 하나씩 채우지 않는 한 길이다. 색 기본은 흰색(머티리얼 색이 그대로 보인다).
         */
        [[nodiscard]] static MeshVertex make( const float3& position, const float3& normal, const float2& uv, const float4& color = float4{ 1.0f, 1.0f, 1.0f, 1.0f } )
        {
            return MeshVertex{
                { position._x, position._y, position._z },
                { normal._x, normal._y, normal._z },
                { uv._x, uv._y },
                { color._x, color._y, color._z, color._w },
                { 0.0f, 0.0f, 0.0f, 0.0f }
            };
        }

        // 칸은 배열 그대로 둔다(정점 스트림 · meshopt 가 stride 로 읽는 배치). 벡터로 읽고 쓰는 길은 아래 함수들이다.
        [[nodiscard]] float3 getPosition() const { return float3{ _arrPosition[0], _arrPosition[1], _arrPosition[2] }; }
        [[nodiscard]] float3 getNormal() const { return float3{ _arrNormal[0], _arrNormal[1], _arrNormal[2] }; }
        void                 setPosition( const float3& position )
        {
            _arrPosition[0] = position._x;
            _arrPosition[1] = position._y;
            _arrPosition[2] = position._z;
        }
        void setNormal( const float3& normal )
        {
            _arrNormal[0] = normal._x;
            _arrNormal[1] = normal._y;
            _arrNormal[2] = normal._z;
        }
        void setUV( const float2& uv )
        {
            _arrUV[0] = uv._x;
            _arrUV[1] = uv._y;
        }
        [[nodiscard]] float2 getUV() const { return float2{ _arrUV[0], _arrUV[1] }; }
        /** @brief 탄젠트의 x · y · z 입니다. w(손잡이 · 이음매 값)는 `_arrTangent[3]` 과 `makeSeamTangentW` 가 다룬다. */
        [[nodiscard]] float3 getTangent() const { return float3{ _arrTangent[0], _arrTangent[1], _arrTangent[2] }; }
        void                 setTangent( const float3& tangent )
        {
            _arrTangent[0] = tangent._x;
            _arrTangent[1] = tangent._y;
            _arrTangent[2] = tangent._z;
        }
        void setColor( const float4& color )
        {
            _arrColor[0] = color._x;
            _arrColor[1] = color._y;
            _arrColor[2] = color._z;
            _arrColor[3] = color._w;
        }

        /** @brief 이음매 정점이면 true 입니다(W 의 크기). 탄젠트 칸에 다른 데이터를 싣는 메시(지형)에서는 뜻이 없다. */
        [[nodiscard]] bool isOnSeam() const { return _arrTangent[3] != 0.0f && -kSeamTangentThreshold < _arrTangent[3] && _arrTangent[3] < kSeamTangentThreshold; }
        /** @brief 이음매 정점이 든 변 묶음의 비트입니다(`kSeamEdgeGroupCount` 개). 이음매가 아니면 0 입니다. */
        [[nodiscard]] uint32 getSeamEdgeMask() const
        {
            const float32 magnitude = _arrTangent[3] < 0.0f ? -_arrTangent[3] : _arrTangent[3];
            return isOnSeam() ? MathUtil::roundToInt<uint32>( magnitude * kSeamCodeScale ) - 1u : 0u;
        }
    };

    /**
     * @struct MeshSkinVertex
     * @brief 스킨드 메시 정점 하나의 본 영향(본 번호 4개와 가중치 4개)입니다. 가중치 합은 1이고, 쓰지 않는 슬롯의 가중치는 0입니다.
     * @details 본 번호는 메시가 따르는 스켈레톤의 본 순서다(`Skeleton`). `Mesh` 가 정점과 같은 순서, 같은 길이로 가지고 있다.
     */
    struct MeshSkinVertex
    {
        /** @brief 정점 하나가 따르는 본 수의 상한입니다. */
        static constexpr uint32 kMaxInfluence = 4;

        uint16  _arrJoint[kMaxInfluence]{ 0, 0, 0, 0 };
        float32 _arrWeight[kMaxInfluence]{ 1.0f, 0.0f, 0.0f, 0.0f };

        /** @brief 어느 본도 따르지 않는 영향(가중치 모두 0)입니다. 스킨이 없는 정점을 스킨 있는 형상에 섞을 때 씁니다. */
        [[nodiscard]] static MeshSkinVertex makeZeroWeight()
        {
            MeshSkinVertex skin;
            skin._arrWeight[0] = 0.0f;
            return skin;
        }
    };

    /**
     * @struct GPUMorphVertex
     * @brief 모프 · 스킨 레스트 정점 하나입니다. GPU 에서는 float4 셋(위치 · 노멀 · 탄젠트)으로 보입니다(`g_RestVertices`, mesh_morph · mesh_skin.hlsl). 결과는 `GPUDeformResult` 다.
     * @details 셰이더 쪽은 구조체가 아니라 `StructuredBuffer<float4>` 다. 주의: 구조체로 선언하면 레이아웃이 네 백엔드에서
     *          같아도 OpenGL 만 같은 원소의 두 멤버를 다른 원소에서 읽는다. 그래서 버퍼의 원소는 float4 이고 정점당
     *          `shaderslot::kMorphFloat4PerVertex` 개다. 이 구조체는 CPU 가 채우는 형태일 뿐이며, 바이트 배치는 float4 셋과 같다.
     *          스킨 원본을 올리는 렌더 프록시(`MeshRenderData`)와 변형 풀(`GPUDeformPool`)이 함께 쓴다.
     */
    struct GPUMorphVertex
    {
        float4 _position{}; ///< w 는 쓰지 않습니다(정렬용).
        float4 _normal{};   ///< 변형된 노멀입니다. 컴퓨트가 위치와 같이 다시 만듭니다. w 는 쓰지 않습니다.
        float4 _tangent{};  ///< 변형된 탄젠트(xyz)입니다. 노멀과 같이 돌립니다 — 없으면 노멀 맵이 레스트 탄젠트로 칠해진다. w 는 레스트의 바이탄젠트 부호입니다.

        /** @brief 정점의 위치 · 노멀 · 탄젠트를 담습니다. 컴퓨트가 변형된 노멀 · 탄젠트를 만들려면 원래 값이 있어야 한다. */
        [[nodiscard]] static GPUMorphVertex fromVertex( const MeshVertex& vertex )
        {
            return GPUMorphVertex{
                float4{ vertex.getPosition(), 1.0f },
                float4{ vertex.getNormal(), 0.0f },
                float4{ vertex._arrTangent[0], vertex._arrTangent[1], vertex._arrTangent[2], vertex._arrTangent[3] }
            };
        }
    };

    /**
     * @struct MeshBuildVertex
     * @brief 도형 생성기가 삼각형을 다루는 동안 위치 · 노멀 · UV · 색을 함께 옮기는 정점입니다(`PrimitiveMeshBuilder`). 메시에 넣을 정점은 `MeshVertex::make` 로 짓는다.
     */
    struct MeshBuildVertex
    {
        float3 _position{};
        float3 _normal{};
        float2 _uv{};
        float4 _color{ 1.0f, 1.0f, 1.0f, 1.0f };
    };

    /**
     * @brief GPU 메시 정점의 속성 스트림 형식입니다. 메시마다 고르고(`Mesh::setVertexFormat`), PSO 가 같은 형식으로 레이아웃을 짓는다(`RHIPipelineStateDesc::_meshVertexFormat`).
     * @details 위치 스트림(슬롯 0, float3)은 두 형식이 같다. 언리얼이 메시 종류마다 vertex factory 로 정점 선언을 고르는 자리다.
     *          메시가 고르는 값이라 RHI 헤더가 아니라 여기 둔다 — 게임이 보는 `Mesh.h` 가 RHI 헤더 없이 쓴다(스트림 크기 · 바인딩은 `RHIMeshVertexStreams`).
     */
    ENUM()
    enum class MeshVertexFormat : uint8
    {
        Packed,        ///< 노멀 · 탄젠트 snorm8x4, UV float2, 색 half4(24 B). 노멀 · 탄젠트가 단위 벡터인 일반 메시
        HighPrecision, ///< 노멀 float3, UV float2, 색 float4, 탄젠트 float4(52 B). 색 · 탄젠트 칸에 단위 벡터가 아닌 데이터를 싣는 메시(지형 형태 변환) — 언리얼의 고정밀 탄젠트 옵션 자리
        Count,
    };
} // namespace sw
