/**
 * @file MeshAssetFormat.h
 * @brief 메시 에셋 파일(`.mesh`)의 바이너리 형식입니다. 런타임(`MeshCache`)이 읽고, 에디터의 모델 임포터가 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshImpostor.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief `.mesh` 가 정점 색을 담는 꼴입니다. 색 칸에 색이 아닌 값(물 깊이(m) · 부호 있는 흐름 방향)을 싣는 메시는 `Float32` 를 고른다.
     * @details 언리얼 정점 색(FColor)처럼 기본은 8 비트다. Godot 의 CUSTOM 채널처럼 데이터 칸이 필요한 메시만 float 를 덧붙인다(`DCOL` 덩어리).
     */
    ENUM()
    enum class MeshVertexColorEncoding : uint8
    {
        Unorm8,  ///< 정점마다 `unorm8x4`(0..1 밖은 잘린다)
        Float32, ///< 위에 더해 `DCOL` 덩어리가 정점마다 float32 4 개를 그대로 싣는다(읽기는 이 값을 쓴다)
    };

    /**
     * @struct MeshAssetData
     * @brief `.mesh` 하나의 내용입니다. 고유 정점과 인덱스(삼각형마다 셋), 스킨드 메시면 정점별 스킨 가중치와 역 바인드를 담습니다.
     */
    struct MeshAssetData
    {
        vector<MeshVertex>      _listVertex;
        vector<uint32>          _listIndex;                                        ///< 삼각형마다 정점 번호 셋(`Mesh::getIndices`). 비면 쓰기 · 읽기가 거절합니다
        vector<MeshSkinVertex>  _listSkinVertex;                                   ///< 비었거나 `_listVertex` 와 같은 길이입니다.
        vector<MeshMorphTarget> _listMorphTarget;                                  ///< 모프 타깃(블렌드 셰이프). 없으면 비어 있습니다
        vector<MeshSection>     _listSection;                                      ///< 구간(머티리얼 구간 · 시점 가시성). 없으면 비어 있습니다(`SECT` 덩어리)
        vector<MeshLODLevel>    _listLOD;                                          ///< LOD 1 이상(낮은 상세 단계). 없으면 비어 있습니다(`LODS` 덩어리)
        MeshSkinBinding         _skinBinding;                                      ///< 본마다 역 바인드와 본 배치 지문입니다. 비면 스킨이 없습니다.
        MeshImpostor            _impostor;                                         ///< 팔면체 임포스터 서술(`IMPO` 덩어리). 프레임 수가 0 이면 없습니다
        MeshVertexColorEncoding _colorEncoding{ MeshVertexColorEncoding::Unorm8 }; ///< 정점 색을 담는 꼴(`DCOL` 덩어리가 있으면 `Float32`)
        MeshWeldTable           _weldTable{};                                      ///< 구워 온 용접 번호 표. 읽은 스킨드 메시만 가진다. 쓰기는 이 칸을 보지 않고 정점 · 모프에서 만든다

        /** @brief 스킨이 있으면 true 입니다. */
        bool hasSkin() const { return _skinBinding.hasSkinFor( _listSkinVertex.size(), _listVertex.size() ); }
    };

    /**
     * @brief 내장 도형의 목록입니다(이름, 생성 식). 이름 상수(`MeshAssetFormat::kBuiltinCube` 등) · 이름 표(`MeshAssetFormat::kArrBuiltinName`)와 생성 함수 표(`PrimitiveMeshBuilder.cpp`)가 이 한 벌을 펼친다.
     * @details 생성 식은 `PrimitiveMeshBuilder.cpp` 에서만 펼치므로 그 파일의 이름을 쓴다.
     */
#define SW_BUILTIN_MESH_LIST( X )                                                                              \
    X( Cube, PrimitiveMeshBuilder::createBuiltinCube() )                                                       \
    X( Quad, createBuiltinQuad() )                                                                             \
    X( Sprite, createBuiltinSprite() )                                                                         \
    X( Plane, PrimitiveMeshBuilder::createBuiltinPlane() )                                                     \
    X( PlaneDense, PrimitiveMeshBuilder::createBuiltinPlane( PrimitiveMeshBuilder::kDensePlaneSegmentCount ) ) \
    X( Sphere, createBuiltinSphere( kSphereStackCount, kRoundSliceCount ) )                                    \
    X( Cylinder, createBuiltinCylinder( kRoundSliceCount ) )                                                   \
    X( Capsule, createBuiltinCapsule( kCapsuleStackCount, kRoundSliceCount ) )                                 \
    X( Cone, createBuiltinCone( kRoundSliceCount ) )                                                           \
    X( GrassClump, createBuiltinGrassClump( kGrassBladeCount ) )

    /**
     * @struct MeshAssetFormat
     * @brief `.mesh` 파일은 헤더(40바이트), 고유 정점 배열, (스킨이 있으면) 정점별 스킨 가중치, 인덱스(삼각형마다 셋 — 폭은 `getIndexBytes`)로 이루어집니다. 모든 값은 리틀 엔디언입니다.
     * @details 헤더는 다음 순서입니다. 매직 `SWMS`(4바이트), 버전(uint32), 정점 수(uint32, 0 이 아님), 인덱스 수(uint32, 3 의 배수이고 0 이 아님), 정점 크기(uint32, 압축 정점의 바이트 수 32),
     *          스킨 본 수(uint32, 0 이면 스킨 없음), UV 경계(float32 4 개 — 최소 u · v, 최대 u · v)입니다.
     *          UV 경계는 기본 정점과 모든 LOD 의 UV 를 덮고, 정점의 UV 는 이 사각형 안으로 정규화한 `unorm16x2` 입니다(오차는 경계 폭의 1/65535).
     *          그 뒤에 정점마다 32 바이트가 옵니다: 위치 float32 3개(12), 노멀 `OctahedralNormal`(4), 탄젠트 `OctahedralNormal`(4 — xyz 는 쓰기가 `MeshTangentBuilder::computeTangents` 로 구한다),
     *          UV `unorm16x2`(4), 색 `unorm8x4`(4, 0..1 밖은 잘린다), 플래그 uint32(4. 비트 0 이 켜지면 바이탄젠트 부호가 -1, 비트 1 은 이음매 정점, 비트 2..7 은 그 변 묶음(`MeshVertex::getSeamEdgeMask`), 나머지 비트는 0)입니다.
     *          법선 · 탄젠트는 풀면 단위 길이이고 오차가 1e-4 라디안 아래라 위치와 달리 비트까지 같게 돌아오지 않습니다. 스킨 본 수가 0 이 아니면 정점마다 본 번호 4개(uint16)와 가중치 4개(float32)가 옵니다. 본 번호는 스켈레톤 본 순서이고 본 수보다 작습니다.
     *          이어서 본 배치 지문(uint64, 0 이면 배치를 따지지 않음)과 본마다 역 바인드(float32 16 개, 행 우선)가 옵니다 — 역 바인드는 스켈레톤이 아니라 메시의 값입니다(`MeshSkinBinding`).
     *          스킨의 마지막은 정점마다의 형상 정점 번호입니다(`MeshWeldTable::_listVertexToWelded`, 폭은 인덱스와 같다). 번호는 처음 나온 순서로 하나씩 늘어야 합니다.
     *          그 뒤에 인덱스 수만큼의 번호가 옵니다(번호는 정점 수보다 작다). 정점이 65536 개 이하면 uint16, 넘으면 uint32 다(`getIndexBytes` — 정점 수가 폭을 정해 머리에 따로 적지 않는다).
     *          그 뒤에 선택 청크가 0개 이상 옵니다. 청크는 이름(4바이트), 길이(uint32), 내용으로 이루어집니다. 지금 아는 청크는 `MRPH`(모프 타깃), `SECT`(구간 —
     *          구간 수, 구간마다 이름 길이와 이름, 첫 인덱스 · 인덱스 수 · 시점 가시성의 uint32), `SSRC`(구간 날 이름 — `SECT` 뒤에 오고 구간 수, 구간마다 원본 머티리얼 · 메시 이름), `LODS`(낮은 상세 단계 — 단계 수, 단계마다 단순화 오차 float32(메시 공간 단위) ·
     *          정점 수 uint32 · 인덱스 수 uint32 · 그 수만큼의 정점(머리 뒤 정점과 같은 32 바이트 압축 배치, 탄젠트는 단계마다 따로 구한다) · 인덱스(번호는 그 단계 정점 안, 폭은 그 단계 정점 수로 정한다))과, 스킨드 메시의 `LSKN`(낮은 상세 단계의 스킨 —
     *          `LODS` 뒤에 오고 단계 수, 단계마다 정점 수 uint32 · 그 수만큼의 스킨 정점(머리 뒤 스킨과 같은 24 바이트 배치)), `IMPO`(팔면체 임포스터 — 한 축 프레임 수 uint32 ·
     *          프레임 해상도 uint32 · 경계 구 중심 float32 3 개 · 반지름 float32, 아틀라스는 옆 폴더의 DDS 두 장 `MeshImpostor::makeAlbedoPath`), `DCOL`(정점 색 float32 4 개를
     *          기본 정점 · LOD 단계 정점 차례로 — `MeshVertexColorEncoding::Float32` 일 때만 쓰고 `LODS` 뒤에 온다)이고,
     *          모르는 청크와 같은 청크가 두 번 오는 파일은 거절합니다. `MRPH` 는 타깃 수, 타깃별 이름 길이와 이름, 차이 수, 차이 목록(정점 번호 uint32, 위치 차이 3개와 노멀 차이 3개의 float32)을 담습니다.
     *          스킨드 메시의 타깃은 차이 목록 뒤에 형상 정점에 처음 닿는 차이의 수와 번호(uint32, 오름차순 — `MeshWeldTable::_listMorphFirstDelta`)를 더 담습니다.
     *          LOD 가 없는 파일은 LOD 0 하나입니다.
     *          읽기는 지금 형식만 받습니다. 버전이나 정점 크기가 다르거나 파일 길이가 헤더 및 청크와 맞지 않으면 거절합니다. 이전 형식 리더는 두지 않고,
     *          형식을 바꾸면 원본에서 다시 임포트합니다.
     */
    REFLECT( DevReflect )
    struct SW_API MeshAssetFormat
    {
        REFLECT_BODY( DevReflect );
        /** @brief 지금 판입니다(머리는 .cpp 의 `FormatDesc` — 임포트 스탬프가 섞는다). 레이아웃을 바꾸면 올리고 모델 원본을 다시 임포트합니다. */
        static constexpr uint32 kVersion = 1;
        /** @brief 헤더의 바이트 수입니다(고정 필드 24 + UV 경계 float32 4 개). */
        static constexpr uint32 kHeaderSize = 40;
        /** @brief 파일의 정점 하나의 바이트 수입니다(압축 배치 — 메모리의 `MeshVertex` 는 64 바이트 float32 16 개이고 읽을 때 풉니다). */
        static constexpr uint32 kVertexSize = 32;
        /** @brief 스킨 정점 하나의 바이트 수입니다(uint16 4 개 + float32 4 개). */
        static constexpr uint32 kSkinVertexSize = 24;
        /** @brief 역 바인드 하나의 바이트 수입니다(float32 16 개). */
        static constexpr uint32 kInverseBindSize = 64;
        /** @brief 인덱스를 uint16 으로 쓸 수 있는 정점 수의 상한입니다(번호 0..65535). */
        static constexpr uint32 kMaxShortIndexVertexCount = 65536;
        /**
         * @brief 정점 @p vertexCount 개를 가리키는 인덱스 하나의 바이트 수입니다. 상한 이하면 2, 넘으면 4 입니다.
         * @details 파일과 GPU 인덱스 버퍼(`MeshRenderData`)가 같은 규칙을 쓴다 — 언리얼 `FRawStaticIndexBuffer` 의 16/32 비트 선택과 같은 자리다.
         */
        static constexpr uint32 getIndexBytes( uint32 vertexCount ) { return vertexCount <= kMaxShortIndexVertexCount ? 2u : 4u; }
        /** @brief 메시 에셋 확장자입니다. */
        static constexpr string_view kExtension = ".mesh";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 내장 도형 하나하나의 이름 상수(`kBuiltinCube` …)입니다. 코드가 내장 도형을 고를 때 이름 글을 다시 적지 않고 이것을 쓴다. */
#define SW_BUILTIN_MESH_CONSTANT( name, createExpression ) static constexpr string_view kBuiltin##name = #name;
        SW_BUILTIN_MESH_LIST( SW_BUILTIN_MESH_CONSTANT )
#undef SW_BUILTIN_MESH_CONSTANT
        /**
         * @brief 파일이 아니라 엔진이 만드는 내장 도형의 이름입니다(`PrimitiveMeshBuilder::createPrimitive` 가 이 표의 철자 그대로만 받는다). 메시 칸(`AssetRef<MeshAssetFormat>`)은 `.mesh` 경로나 이 이름을 받는다.
         * @details 언리얼은 내장 도형을 엔진 콘텐츠의 에셋(`/Engine/BasicShapes/Cube`)으로 두고 Godot 은 `PrimitiveMesh` 리소스로 둔다(기억에 의존) — 여기는 파일이 없어 종류가 이름을 가진다.
         */
#define SW_BUILTIN_MESH_NAME( name, createExpression ) kBuiltin##name,
        static constexpr string_view kArrBuiltinName[] = { SW_BUILTIN_MESH_LIST( SW_BUILTIN_MESH_NAME ) };
#undef SW_BUILTIN_MESH_NAME
        /** @brief 이 에셋 종류입니다(등록은 `MeshAssetFormat.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType =
            AssetTypeDesc{ "MeshAssetFormat", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} }.withBuiltinNames( kArrBuiltinName );

        /** @brief 경로가 메시 에셋(`.mesh`)을 가리키는지 확인합니다. 내장 도형 이름("Cube" 등)은 해당하지 않습니다. */
        static bool isMeshAssetPath( string_view path );

        /** @brief 내용을 @p path 에 씁니다(부모 폴더를 만듭니다). */
        [[nodiscard]] static bool saveToFile( const AbsolutePath& absPath, const MeshAssetData& data );
        /** @brief 에셋 경로(또는 OS 절대 경로)의 `.mesh` 를 읽습니다. 팩 파일과 느슨한 파일 모두 `AssetPaths` 로 읽습니다. */
        [[nodiscard]] static bool loadFromAsset( const AssetID& assetID, MeshAssetData& outData );

    private:
        /** @brief 내용을 `.mesh` 바이트로 만듭니다. 탄젠트와 스킨드 메시의 용접 번호 표는 정점에서 구합니다(받은 탄젠트 · 표는 쓰지 않습니다). */
        FUNCTION( TestCallable )
        static void makeBytes( const MeshAssetData& data, vector<uint8>& outBytes );
        /** @brief `.mesh` 바이트를 읽습니다. 형식이 맞지 않으면(본 번호가 본 수를 넘는 것, 길이 1 이 아니거나 부호가 ±1 이 아닌 탄젠트 포함) false 이고 @p outData 는 비웁니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool readFromBytes( const uint8* pData, size_t size, MeshAssetData& outData );
    };
} // namespace sw
