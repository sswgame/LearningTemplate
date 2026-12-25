/**
 * @file ModelImportUtil.h
 * @brief 모델 임포트 조각이 함께 쓰는 원본 폴더 규칙, 임포트 정점 · 합친 메시 타입, cgltf 할당자, 좌표계 변환, 접근자 읽기, 이름 규칙을 담습니다.
 * @note 임포터 내부 전용입니다. 공개 API 는 `ModelImporter.h` 입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include <cgltf.h>

namespace sw
{
    struct BoneTransform;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct ModelImportUtil
     * @brief 모델 임포트 조각이 함께 쓰는 원본 폴더 규칙, 임포트 정점 · 합친 메시 타입, cgltf 할당자, 좌표계 변환, 접근자 읽기, 이름 규칙을 담습니다.
     */
    struct ModelImportUtil
    {
        /** @brief 스탬프 파일의 머리 줄입니다. */
        static constexpr string_view kImportDigestHeader = "SWMODELIMPORT 0";

        /** @brief 임포터 버전입니다. 같은 원본에서 다른 결과가 나오게 바꿨다면 올립니다. 원본 해시에 섞입니다. */
        static constexpr uint32 kImporterVersion = 3;

        /** @brief 원본 옆에 두는 부가 데이터(클립 반복, 알림, 커브) 파일의 접미사입니다. */
        static constexpr string_view kClipDataSuffix = ".clips.json";

        /** @brief 스킨드 모델 옆 폴더에서 부착 메시를 담는 폴더 이름입니다. */
        static constexpr string_view kPartFolder = "parts";

        /** @brief 클립을 담는 형식 폴더 이름입니다(`ModelImporter::makeImportedFormatFolder`). */
        static constexpr string_view kClipFolder = "animation";

        /** @brief 스켈레톤을 담는 형식 폴더 이름입니다. */
        static constexpr string_view kSkeletonFolder = "rigs";

        /** @brief 머티리얼 · 꺼낸 손 머티리얼을 담는 형식 폴더 이름입니다. */
        static constexpr string_view kMaterialFolder = "materials";

        /** @brief 정점 하나가 받는 본 영향 수입니다(`JOINTS_0`, `WEIGHTS_0`). */
        static constexpr uint32 kInfluenceCount = 4;

        /** @brief 인덱스를 펼치기 전의 정점입니다. 노멀이 없던 정점은 펼칠 때 면 노멀을 받습니다. */
        struct ImportVertex
        {
            float3  _position{};
            float3  _normal{};
            float2  _uv{};
            float4  _color{ 1.0f, 1.0f, 1.0f, 1.0f };
            uint16  _arrJoint[kInfluenceCount]{ 0, 0, 0, 0 };
            float32 _arrWeight[kInfluenceCount]{ 1.0f, 0.0f, 0.0f, 0.0f };
            bool    _bHasNormal{ false };
        };

        /** @brief 여러 프리미티브를 합친 인덱스 메시입니다. 모프 타깃은 이름이 같은 것끼리 합치고, 타깃마다 정점별 차이를 보관합니다(없는 정점은 0). */
        struct ImportMesh
        {
            vector<ImportVertex>   _listVertex;
            vector<uint32>         _listIndex;
            vector<hashed_string>  _listMorphName;
            vector<vector<float3>> _listMorphPosition; ///< [타깃][정점] 위치 차이(엔진 공간)
            vector<vector<float3>> _listMorphNormal;   ///< [타깃][정점] 노멀 차이(엔진 공간)
            /** @brief 삼각형마다 그 프리미티브의 머티리얼입니다. 머티리얼 구간을 나눌 때 씁니다. */
            vector<const cgltf_material*> _listTriangleMaterial;
            /** @brief 삼각형마다 그 프리미티브의 glTF 메시입니다. VRM 1인칭 가시성(메시마다 정해진다)으로 구간을 나눌 때 씁니다. */
            vector<const cgltf_mesh*> _listTriangleSourceMesh;
            uint32                    _skippedPrimitiveCount{ 0 };
            string                    _baseColorTextureURI;
            /** @brief 머티리얼의 baseColorFactor 를 정점 색에 곱할지 정합니다. VRM 은 머티리얼이 색을 가지고 있으므로 끕니다. 두 번 곱하지 않기 위해서입니다. */
            bool _bBakeMaterialColor{ true };
        };

        /**
         * @brief 스킨드 프리미티브를 읽을 때 쓰는 본 매핑입니다.
         * @details `_listJointToBone` 은 스킨의 관절 순서를 (정렬된) 스켈레톤의 본 순서로 바꿉니다. 스킨이 없는 프리미티브를 스킨드 메시에 합칠 때는
         *          모든 정점을 `_rigidBone` 에 가중치 1 로 묶습니다.
         */
        struct SkinBinding
        {
            const cgltf_skin* _pSkin{ nullptr };
            vector<int32>     _listJointToBone;
            uint16            _rigidBone{ 0 };
        };

        static bool isSourceModel( string_view path );

        static void* allocate( void* pUser, cgltf_size size );

        static void free( void* pUser, void* pAddress );

        /** @brief cgltf 가 sw 할당자를 쓰게 하는 옵션을 만듭니다. 할당량이 메모리 태그에 잡힙니다. */
        static cgltf_options makeParams();

        /** @brief glTF 의 바깥 파일 URI 인지입니다(`data:` 로 본문에 든 것과 빈 것은 아니다). */
        static bool isExternalURI( const utf8* pURI );
        /**
         * @brief 원본 @p sourcePath 옆 URI @p pURI 의 디스크 경로입니다 — 퍼센트 표기(`%20`)와 `../` 를 풉니다.
         * @details glTF 의 URI 는 RFC 3986 이라 공백 · 한글이 든 파일 이름이 퍼센트 표기로 온다. 버퍼 · 이미지를 여는 곳과 해시를 재는 곳이 모두 이것을 지난다.
         *          받아 온 원본은 믿지 않는다: 풀어 낸 자리(링크까지 푼 실제 자리)가 원본이 든 뿌리(`findSourceTreeRoot`) 밖이면 오류를 남기고 빈 경로다.
         *          가두지 않으면 `../../.ssh/id_rsa` · 절대 경로를 가리킨 glTF 한 벌이 그 파일을 텍스처 원본으로 꺼내 커밋하게 한다.
         */
        [[nodiscard]] static AbsolutePath resolveURI( const AbsolutePath& sourcePath, const utf8* pURI );
        /**
         * @brief 원본 @p sourcePath 가 든 원본 트리입니다 — 가장 가까운 `models`(`ModelImporter::kImportFolder`) 조상의 부모(`Content/common/raw`).
         *        그런 조상이 없으면 원본의 폴더다(`../` 를 받지 않는다).
         */
        [[nodiscard]] static AbsolutePath findSourceTreeRoot( const AbsolutePath& sourcePath );
        /**
         * @brief 바깥 파일을 가리키는 버퍼 URI 가 모두 `resolveURI` 로 풀리면 true 입니다. `cgltf_load_buffers` 는 버퍼 파일을 스스로 열어 앞에서 거른다.
         * @return 하나라도 뿌리 밖이면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool areBufferFilesConfined( const cgltf_data& data, const AbsolutePath& sourcePath );
        /**
         * @brief 원본 바이트 @p listByte 가 가리키는 바깥 파일(버퍼 · 이미지)의 내용을 @p hash 에 섞습니다.
         * @details 텍스처 원본 폴더(`Content/<x>/raw/textures/`)의 이미지는 섞지 않는다 — 결과는 그 텍스처의 경로만 적고 내용은 텍스처 임포트가 따라간다. 채널을 다시 묶는 이미지(`ModelImportMaterial::isPackedImage`)는 섞는다. 없는 파일은 임포트가 오류로 알린다.
         * @param outListInput 섞은 바깥 파일의 자리를 더합니다(입력 기록 — `IAssetSourceImporter::computeSourceHash`).
         */
        [[nodiscard]] static uint64 mixExternalFiles( const AbsolutePath& sourcePath, const vector<uint8>& listByte, uint64 hash, vector<AbsolutePath>& outListInput );

        /** @brief 메시의 @p targetIndex 번째 모프 타깃 이름을 만듭니다. `extras.targetNames` 를 쓰고(cgltf 는 `target_names` 로 읽는다), 없으면 "target<번호>" 입니다. */
        static hashed_string makeMorphTargetName( const cgltf_mesh* pMesh, cgltf_size targetIndex );

        /**
         * @brief glTF 공간을 엔진 공간으로 바꿉니다. X 를 뒤집습니다.
         * @details glTF 는 오른손 좌표계이고 +Y 가 위, 앞이 +Z 이다. 엔진은 왼손 좌표계이고 +Y 가 위, 앞이 +Z 이다.
         *          엔진의 카메라는 기본으로 +Z 를 보고 화면 오른쪽이 +X 이며, 앞면은 시계 방향(`(b-a)×(c-a)` 가 바깥)이다.
         *          X 하나를 뒤집으면 위와 앞은 그대로이고 손잡이만 바뀐다. 유니티의 glTF 임포터도 같은 방식이다.
         *          거울상은 감김도 뒤집으므로 삼각형마다 두 정점을 맞바꾼다(`appendPrimitive`). UV 는 둘 다 왼쪽 위가 원점이라 그대로 둔다.
         */
        static float3 convertToEngineSpace( const float3& value );

        /** @brief 회전을 엔진 공간으로 바꿉니다. X 거울상에서는 회전축의 Y, Z 성분이 뒤집히므로 q = (x, -y, -z, w) 입니다. */
        static quaternion convertRotationToEngineSpace( const quaternion& value );

        /**
         * @brief 행렬을 엔진 공간으로 바꿉니다. S · M · S (S = diag(-1, 1, 1, 1)) 이므로 0 행과 0 열을 뒤집습니다(대각 [0][0] 은 그대로).
         * @details glTF 의 열 우선 배열을 행 우선으로 읽으면 전치가 되어 행 벡터 규약 행렬이 된다. 엔진의 `float4x4` 와 같은 뜻이다.
         */
        static float4x4 convertMatrixToEngineSpace( const float32 ( &arrColumnMajor )[16] );

        /** @brief 본 변환을 glTF 공간에서 엔진 공간으로 바꿉니다. */
        static BoneTransform convertTransformToEngineSpace( const BoneTransform& value );

        /** @brief 접근자 원소 하나를 float 로 읽습니다(정규화 정수 포함). 접근자가 없거나 읽지 못하면 false 입니다. */
        [[nodiscard]] static bool readFloats( const cgltf_accessor* pAccessor, cgltf_size index, float32* pOutValue, cgltf_size count );

        /**
         * @brief 접근자 하나를 통째로 float 배열로 읽습니다(`cgltf_accessor_unpack_floats` — 희소 · 정규화 정수 포함). 원소마다 @p componentCount 칸입니다.
         * @details 접근자가 없거나, 원소의 성분 수가 다르거나, 다 읽지 못하면 오류를 남기고 false 입니다. 원소 하나씩 읽다 실패한 성분을 0 으로 남기던 읽기를 대신한다.
         */
        [[nodiscard]] static bool unpackFloats( const cgltf_accessor* pAccessor, cgltf_size componentCount, vector<float32>& outListValue );

        /** @brief glTF 객체(노드 · 메시 · 머티리얼 · 이미지)의 이름입니다. @p pName 이 없거나 비면 "<@p prefix><@p index>" 입니다. */
        static string makeNameOrNumbered( const utf8* pName, string_view prefix, uint64 index );
        /** @brief 노드 이름을 만듭니다. 이름이 없으면 "node<번호>" 입니다. */
        static string makeNodeName( const cgltf_data& data, const cgltf_node& node );
        /** @brief 메시 이름을 만듭니다. 이름이 없으면 "mesh<번호>" 입니다(VRM 1인칭 주석이 메시를 이 이름으로 가리킨다). */
        static string makeMeshName( const cgltf_data& data, const cgltf_mesh& mesh );

        /** @brief 파일 이름으로 쓸 소문자 문자열을 만듭니다. 에셋 이름 규칙 `[a-z0-9_.-]` 밖의 글자는 '_' 로 바꿉니다. */
        static string makeFileStem( string_view name );

        /** @brief 곁 폴더 안의 `<stem><extension>` 경로입니다(스켈레톤 · 클립 표 · 얼굴 리그 · 리그 · 프리팹이 같은 이름 규칙을 쓴다). */
        static AbsolutePath makeSidePath( const AbsolutePath& sideFolder, string_view stem, string_view extension );

        /**
         * @brief 이미 쓴 이름(@p inoutUniqueUsedStem)과 겹치지 않는 파일 이름을 고르고 그 집합에 더합니다. 처음이면 @p baseStem, 쓰였으면 `_1` 부터 번호를 붙인다("sword", "sword_1").
         * @details 번호를 바탕 이름의 쓰인 수로 매기면 원본에 이미 있는 `a_1` 과 두 번째 `a` 가 같은 `a_1` 이 된다(a, a, a_1). 지어 낸 이름까지 집합으로 본다(`EditorNaming::makeNumbered` 와 같은 꼴).
         */
        static string makeUniqueStem( string_view baseStem, unordered_set<string>& inoutUniqueUsedStem );

        /** @brief 머티리얼 XML 에 쓰는 수입니다(소수 여섯 자리까지). 음의 0 은 0 으로 쓴다(부호를 뒤집은 0 이 "-0" 으로 남지 않게 — -0 + 0 = +0). */
        static string formatMaterialNumber( float32 value );
        /** @brief 머티리얼 XML 에 쓰는 색("r g b a")입니다. */
        static string formatMaterialColor( const float4& color );
    };
} // namespace sw::editor
