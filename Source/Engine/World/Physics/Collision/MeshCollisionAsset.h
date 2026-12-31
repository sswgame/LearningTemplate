/**
 * @file MeshCollisionAsset.h
 * @brief 메시에서 미리 만든 충돌 데이터(`.meshcollision`)입니다. 가까운 정점을 합친 점과 삼각형, 이름 붙은 구간, 그리고 그것으로 미리 지은 백엔드 셰이프를 담습니다.
 * @details 모델 임포트(`ModelImportRule::_bMeshCollision`)와 스플라인 길 쿠킹이 `.mesh` 옆에 쓰고, 볼록 껍질 · 삼각 메시 셰이프(`PhysicsShapeDesc3D::_meshCollision`)가 읽는다.
 *          렌더 메시(`.mesh`)를 플레이 중에 다시 읽어 점을 합치거나 삼각형 트리를 짓지 않는다. 씬 미리 읽기(`SceneContentPreload`)가 이 칸을 따라가 바디보다 먼저 읽어 둔다.
 *          언리얼 `UBodySetup` 의 쿠킹된 충돌 데이터 자리다. 구운 셰이프는 백엔드 창구(`PhysicsBackend::cookShape3D`)가 낸 바이트라 여기서는 뜻을 모른다.
 *          물리 라이브러리의 판이 바뀌면 파일이 거절되고 다시 임포트 · 쿠킹한다(`PhysicsBackend::getShapeCookVersion3D`). 점 · 삼각형은 선 그리기가 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MeshAssetData;
    class ValidationContext;

    /** @brief `.meshcollision` 하나의 내용입니다. 파일 머리말을 참고하세요. */
    REFLECT( DevReflect )
    struct SW_API MeshCollisionAsset
    {
        REFLECT_BODY( DevReflect );
        /** @brief 이름 붙은 삼각형 구간입니다. 메시 구간과 같은 이름이고, 메시처럼 구간끼리 겹칠 수 있습니다. */
        struct Section
        {
            hashed_string _name{};
            uint32        _firstIndex{ 0 }; ///< `_listIndex` 안의 첫 자리다(3 의 배수).
            uint32        _indexCount{ 0 }; ///< 인덱스 수다(3 의 배수).
            vector<uint8> _cookedMesh{};    ///< 이 구간의 구운 삼각 메시다. 구간이 전체이거나 비었으면 비어 있다(`findCookedMesh`).
        };

        friend struct AssetTypeLoader;

        /** @brief 현재 형식의 버전입니다. 레이아웃이나 만드는 법을 바꾸면 올립니다(임포트 스탬프가 섞는다). */
        static constexpr FormatDesc kFormat{ "SWMC", 1 };
        static constexpr uint32     kVersion = kFormat._version;
        /** @brief 확장자입니다. */
        static constexpr string_view kExtension = ".meshcollision";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `MeshCollisionAsset.cpp` 의 공유 캐시 줄). */
        static constexpr AssetTypeDesc kAssetType{ "MeshCollisionAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        vector<float3>  _listPoint;        ///< 허용 오차(`PositionWelder`) 안의 정점을 합친 점이다(메시 로컬, 처음 본 순서). 볼록 껍질은 이것만 쓴다.
        vector<uint32>  _listIndex;        ///< 삼각형마다 점 번호 셋이다. 두 점이 같은 삼각형은 없다.
        vector<Section> _listSection;      ///< 메시 구간의 순서대로다.
        vector<uint8>   _cookedMesh;       ///< 삼각형 전체의 구운 삼각 메시다.
        vector<uint8>   _cookedHull;       ///< 점 전부를 감싼 구운 볼록 껍질이다. 백엔드가 껍질을 못 지은 메시는 비어 있다(볼록 껍질 셰이프만 거절된다).
        uint32          _cookVersion{ 0 }; ///< 구운 때의 `PhysicsBackend::getShapeCookVersion3D` 다.
        uint64          _cookedHash{ 0 };  ///< 구운 바이트 전부의 해시다. Jolt 는 되살릴 때 구조를 검사하지 않아 깨진 바이트는 여기서 거절한다.

        /** @brief 메시의 LOD 0 에서 만들고 셰이프를 굽습니다. 정점을 합치고 합쳐져 넓이가 없어진 삼각형을 뺍니다. 같은 메시면 같은 결과입니다. 3D 물리 백엔드가 올라와 있어야 한다. */
        [[nodiscard]] static MeshCollisionAsset makeFromMesh( const MeshAssetData& mesh );
        /**
         * @brief 실행 중에 만든 점 · 삼각형의 삼각 메시를 굽습니다(지형 충돌 — 언리얼 Landscape 가 실행 중에 쿠킹하는 `UBodySetup` 자리). 셰이프의 `_pBuiltMesh` 가 듭니다.
         * @details 구간 · 껍질은 굽지 않고 파일에 쓰지 않는다. 워커 여럿이 나란히 불러도 된다(읽는 것은 인자뿐). 3D 물리 백엔드가 올라와 있어야 한다.
         */
        [[nodiscard]] static MeshCollisionAsset makeTriangleMesh( vector<float3> listPoint, vector<uint32> listIndex );
        /**
         * @brief 실행 중에 만든 점의 볼록 껍질만 굽습니다(파괴 잎 셰이프). 셰이프의 `_pBuiltMesh` 가 듭니다. 백엔드가 껍질을 못 지으면 `_cookedHull` 이 빕니다.
         * @details 삼각형이 없어 볼록 껍질 셰이프만 쓴다. 파일에 쓰지 않는 것과 부르는 조건은 `makeTriangleMesh` 와 같다.
         */
        [[nodiscard]] static MeshCollisionAsset makeConvexHull( vector<float3> listPoint );

        /** @brief 구간 @p section 의 인덱스입니다. 빈 이름이면 전체이고, 그런 구간이 없으면 빈 범위입니다. */
        [[nodiscard]] span<const uint32> findIndices( const hashed_string& section ) const;
        /** @brief 구간 @p section 의 구운 삼각 메시입니다. 구간을 고르는 규칙은 `findIndices` 와 같습니다. */
        [[nodiscard]] span<const uint8> findCookedMesh( const hashed_string& section ) const;
        /** @brief 구조가 맞는지(삼각형 있음, 인덱스 · 구간 범위, 유한한 점, 지금 판으로 구운 삼각 메시) 검사합니다. 틀리면 그 까닭입니다. */
        void validate( ValidationContext& context ) const;
        /** @brief 파일로 씁니다. 부모 폴더가 없으면 만듭니다. 구조가 틀리면 오류를 남기고 쓰지 않습니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /** @brief 메시 경로 옆의 충돌 경로입니다(`a/b.mesh` → `a/b.meshcollision`). */
        static string makePathForMesh( string_view meshPath );

    private:
        /** @brief 점 · 삼각형 · 구간으로 구운 셰이프 칸을 채웁니다. 못 구우면 그 칸은 비고 까닭을 로그에 남깁니다. */
        void cookShapes();
        /** @brief 구운 셰이프 칸(전체 · 구간 · 껍질)의 해시입니다. */
        uint64 computeCookedHash() const;
        /** @brief 에셋 경로의 파일을 읽습니다. 종류의 로더(공유 캐시)만 부른다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 칸 배치입니다. 쓰기와 읽기가 함께 지난다. */
        void serializeBody( StateIO& io );
        /** @brief 바이트로 만듭니다(리틀 엔디언). */
        FUNCTION( TestCallable )
        void makeBytes( vector<uint8>& outBytes ) const;
        /** @brief 바이트를 읽습니다. 매직, 버전, 길이, 구조가 틀리면 false 이고 내용은 부르기 전 그대로입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool readFromBytes( const uint8* pData, size_t size );
    };

    /** @brief 이 종류의 공유 캐시입니다 — 인스턴스화는 `MeshCollisionAsset.cpp` 의 정의 줄이 한다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, MeshCollisionAsset );
} // namespace sw
