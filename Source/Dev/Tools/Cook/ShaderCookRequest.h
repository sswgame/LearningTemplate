/**
 * @file ShaderCookRequest.h
 * @brief 셰이더 쿠킹 요청 하나와 그 규칙(출처 · 구울 형식 · 컴파일 요청 · 이름 충돌)입니다. 요청 수집 · 굽기 · 팩 쿠커가 함께 쓴다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderStage.h"
#include "Engine/System/Config/RHIBackend.h"

namespace sw
{
    struct ShaderCompileDesc;
    struct ShaderEnginePolicy;

    /**
     * @struct ShaderCookRequest
     * @brief 쿠킹할 대상 하나입니다(셰이더, 진입점, 스테이지, define).
     * @details "무엇을 쿠킹할지"는 파이프라인 XML 과 머티리얼에서 나오고(`ShaderCookRequestCollector`), "어떻게 쿠킹하는지"는
     *          그것을 받아 컴파일하는 쪽이 정한다(`ShaderBatchCooker`). 그 둘 사이를 오가는 값이라 여기 있다(그래서
     *          "이 빌드가 무엇을 쿠킹했나"를 밖에서 볼 수 있다).
     */
    struct SW_DEV_TOOLS_API ShaderCookRequest
    {
        /**
         * @brief 출처 묶음 하나(에셋 id 목록)입니다. 메시 패스 × 머티리얼 변형의 묶음은 보기 모드 × 스테이지만큼의 요청이 같이 든다.
         * @details 요청마다 글 목록을 복사하면 요청 × 묶음만큼 할당이 쌓인다(엔진 도메인 수집이 ASan 에서 30 초를 넘었다). 수집기가 묶음마다 한 번 만든다.
         */
        using OriginAssets = shared_ptr<const vector<string>>;

        /**
         * @struct BinaryNameCollision
         * @brief 같은 바이너리 이름에 정본 define 이 다른 두 쿠킹 요청입니다(`findBinaryNameCollisions`). 쿠킹은 이것이 하나라도 있으면 실패로 센다.
         */
        struct BinaryNameCollision
        {
            size_t _firstIndex{ 0 };  ///< 그 이름을 먼저 받은 요청(목록 안 위치)
            size_t _secondIndex{ 0 }; ///< 같은 이름에 다른 define 으로 온 요청 — 쿠킹하지 않는다
            string _fileName;         ///< 겹친 바이너리 이름(확장자 없음)
        };

        string         _shaderPath;
        string         _entryPoint;
        vector<string> _listPermutation;
        /// @brief `_listPermutation` 의 해시입니다. 쿠킹된 파일 이름에 들어갑니다(순서 무관).
        uint64 _permutationHash{ 0 };
        /**
         * @brief 이 요청을 낸 출처입니다. 묶음마다 그 에셋 id(`Content/` 기준 정규화 경로: 파이프라인 XML, 머티리얼, 둘 다)가 모두 팩에 닿으면 이 바이너리가 필요하다.
         * @details 빈 묶음은 늘 필요하다(패스 종류 표 · 엔진 셰이더). 팩 쿠킹의 굽기는 팩이 닿은 출처의 요청만 굽고(`PackCooker::collectReachedAssets`), `--cook-shaders` 는 모두 굽는다. 팩 쿠커도 이 값으로 싣는 것을 고른다:
         *          출처가 하나도 닿지 않은 변형은 싣지 않고(`PackCooker::isStrippedShaderVariant`, 유니티 variant stripping 자리), 닿은 출처가 요청했는데 원본이 닿지 않아 버리는 것은 경고다.
         *          닿지 않은 개발 파이프라인(`deferred_pipeline_gi.xml`)의 셰이더를 버리는 것은 정상이다.
         */
        vector<OriginAssets> _listOrigin;
        /**
         * @brief 이 바이너리가 읽어도 되는 엔진 역할 텍스처(`g_<Role>Index`)의 비트 집합입니다(비트 번호 = 렌더 패스 입력 역할 값, `RenderPassTypeInfo::getReadableRoleMask`).
         * @details 요청을 낸 패스 종류들의 입력 계약을 모두 만족해야 하므로 합칠 때 교집합이다. 모두 켜져 있으면(머티리얼 · 계약 없는 종류) 보지 않는다. 쿠커가 리플렉션과 대조해 밖의 역할을 읽으면 쿠킹 오류다.
         */
        uint64      _readableRoleMask{ ~uint64{ 0 } };
        ShaderStage _stage{ ShaderStage::Vertex };
        /**
         * @brief 이 바이너리를 쓰는 PSO 의 스테이지 전부입니다(지오메트리 · 헐 · 도메인이 들면 그 스테이지가 없는 형식에 굽지 않는다 — `canCreatePipeline`).
         * @details 쓰는 PSO 가 여럿이면 합칠 때 교집합이다. 하나라도 선택 스테이지 없이 쓰면 모든 형식에 굽는다. None 이면 요청 자기 스테이지만 본다.
         */
        ShaderStageFlag _pipelineStages{ ShaderStageFlag::None };
        /**
         * @brief 이 바이너리를 머티리얼 테셀레이션(변위 `MATERIAL_DISPLACEMENT` 의 헐 · 도메인을 붙인 PSO)만 쓰면 참입니다. 합칠 때 둘 다 참이어야 참이다.
         * @details 참이면 런타임 `RHICapabilities::_bMaterialTessellation` 이 거짓인 백엔드의 형식(GL · WebGPU)에 굽지 않는다. 런타임이 그 배치를 그리지 않는다(`FramePSOManager.DisplacementUnsupported`).
         */
        uint8 _bMaterialTessellation{ SW_FALSE };

        /**
         * @brief 출처 묶음 @p listOrigin 가운데 에셋이 모두 @p uniqueReachedAsset 에 든 묶음이 있으면 true 입니다(빈 묶음은 늘 든다).
         * @details 거짓이면 팩에 싣지 않는 변형이다. 굽기(`ShaderBatchCooker` — 닿은 에셋을 받았을 때)와 팩(`PackCooker::isRequestedByReachedOrigin`)이 이 판정 하나를 본다.
         *          팩의 바이너리 표(`PackCooker::CookParams::_mapRequestedShaderBinary`)도 요청의 묶음을 복사하지 않고 같이 든다.
         */
        [[nodiscard]] static bool isAnyOriginReached( const vector<OriginAssets>& listOrigin, const unordered_set<string>& uniqueReachedAsset )
        {
            return ContainerUtil::containsIf( listOrigin, [&uniqueReachedAsset]( const OriginAssets& pGroup )
            {
                return VectorUtil::allOf( *pGroup, [&uniqueReachedAsset]( const string& originAsset )
                { return ContainerUtil::contains( uniqueReachedAsset, originAsset ); } );
            } );
        }

        /**
         * @brief 백엔드 @p backend 가 이 바이너리를 쓰는 PSO(자기 스테이지 + `_pipelineStages`)를 만들 수 있는지입니다(정적 능력 — 장치가 기동 때 더 좁힐 수는 있다).
         * @details 쿠커가 이것으로 그 백엔드에 굽지 않을 바이너리를 고른다. 런타임이 PSO 를 거절하는 칸(`RHIShaderRequest::populateGraphicsStages` 의 `_bGeometryStage` · `_bTessellationStages`,
         *          `MaterialPSOVariantManager` 의 `_bMaterialTessellation`)과 같은 칸을 읽어 셰이더 쪽에 따로 적지 않는다. 열거 범위 밖 값이면 false 입니다.
         */
        [[nodiscard]] bool canCreatePipeline( RHIBackend backend ) const;

        /**
         * @brief 이 요청을 @p targetFormat 으로 굽는 컴파일 요청입니다(굽기와 쿠킹본 판정이 같은 요청으로 기록을 찾는다).
         * @param enginePolicy 쿠킹 시작에 뜬 엔진 설정 사본
         */
        [[nodiscard]] ShaderCompileDesc makeCompileDesc( RHIBackend targetFormat, const ShaderEnginePolicy& enginePolicy ) const;

        /**
         * @brief 같은 바이너리 이름(경로 · 스테이지 · 진입점 · 퍼뮤테이션 해시 16 자리)에 정본 define 이 다른 요청 짝을 찾습니다. 같은 define 의 중복 요청은 짝이 아니다.
         * @details 검사는 일괄 쿠커(`ShaderBatchCooker`) 한 곳에서만 한다 — 팩은 실행 중 바뀌지 않아 로드 때 대조는 두지 않는다(로드마다 비용).
         */
        [[nodiscard]] static vector<BinaryNameCollision> findBinaryNameCollisions( const vector<ShaderCookRequest>& listRequest );
    };
} // namespace sw
