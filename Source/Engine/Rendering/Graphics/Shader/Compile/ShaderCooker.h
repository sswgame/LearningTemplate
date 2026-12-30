/**
 * @file ShaderCooker.h
 * @brief HLSL 소스를 타깃 백엔드(DXIL, SPIR-V, DXBC) 바이트코드로 미리 컴파일(쿠킹)하는 유틸리티입니다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetPaths;

    /**
     * @struct ShaderCookRequest
     * @brief 쿠킹할 대상 하나입니다(셰이더, 진입점, 스테이지, define).
     * @details "무엇을 쿠킹할지"는 파이프라인 XML 과 머티리얼에서 나오고(`ShaderCookRequestCollector`), "어떻게 쿠킹하는지"는
     *          그것을 받아 컴파일하는 쪽이 정한다(`ShaderCooker.cpp`). 그 둘 사이를 오가는 값이라 여기 있다(그래서
     *          "이 빌드가 무엇을 쿠킹했나"를 밖에서 볼 수 있다).
     */
    struct ShaderCookRequest
    {
        /**
         * @brief 출처 묶음 하나(에셋 id 목록)입니다. 메시 패스 × 머티리얼 변형의 묶음은 보기 모드 × 스테이지만큼의 요청이 같이 든다.
         * @details 요청마다 글 목록을 복사하면 요청 × 묶음만큼 할당이 쌓인다(엔진 도메인 수집이 ASan 에서 30 초를 넘었다). 수집기가 묶음마다 한 번 만든다.
         */
        using OriginAssets = shared_ptr<const vector<string>>;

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
         * @brief 이 바이너리를 쓰는 PSO 의 스테이지 전부입니다(지오메트리 · 헐 · 도메인이 들면 그 스테이지가 없는 형식에 굽지 않는다 — `RHIBackendInfoTable::canCreatePipeline`).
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
    };

    /**
     * @struct ShaderCooker
     * @brief HLSL 소스를 타깃 백엔드(DXIL, SPIR-V, DXBC) 바이너리로 미리 컴파일(쿠킹)하고 산출물 이름을 짓는 엔진 유틸리티입니다.
     */
    REFLECT( DevReflect )
    struct SW_API ShaderCooker
    {
        REFLECT_BODY( DevReflect );
        /**
         * @struct BinaryNameCollision
         * @brief 같은 바이너리 이름에 정본 define 이 다른 두 쿠킹 요청입니다(`ShaderCooker::findBinaryNameCollisions`). 쿠킹은 이것이 하나라도 있으면 실패로 센다.
         */
        struct BinaryNameCollision
        {
            size_t _firstIndex{ 0 };  ///< 그 이름을 먼저 받은 요청(목록 안 위치)
            size_t _secondIndex{ 0 }; ///< 같은 이름에 다른 define 으로 온 요청 — 쿠킹하지 않는다
            string _fileName;         ///< 겹친 바이너리 이름(확장자 없음)
        };

        /**
         * @brief 쿠킹한 셰이더 산출물의 접미사입니다(형식 표 `ShaderTargetFormatTable` 의 바이너리 확장자 전부, 리플렉션 매니페스트). 쿠킹 스테이징에만 있다 — 소스 트리에 있으면 낡은 잔재라 팩에 넣지 않는다.
         * @details 형식 표에 확장자를 더하면 여기에도 있어야 한다(`hasEveryTargetExtension` 이 컴파일에서 본다).
         */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            {    ".dxil", AssetSuffixRole::Cooked},
            {    ".dxbc", AssetSuffixRole::Cooked},
            {     ".spv", AssetSuffixRole::Cooked},
            {    ".wgsl", AssetSuffixRole::Cooked},
            {".manifest", AssetSuffixRole::Cooked}, // 파일은 `reflection.manifest` 하나다. 표는 점으로 시작하는 접미사만 받는다
        };

        /** @brief 형식 표의 바이너리 확장자가 모두 `kArrAssetSuffix` 에 있으면 true 입니다. */
        static constexpr bool hasEveryTargetExtension() noexcept
        {
            for ( const ShaderTargetFormatTable::Info& row : ShaderTargetFormatTable::kArrRow )
            {
                bool bFound = false;
                for ( const AssetSuffix& suffix : kArrAssetSuffix )
                {
                    bFound = bFound || suffix._text == string_view( row._pExtension );
                }
                if ( bFound == false )
                    return false;
            }
            return true;
        }

        /** @brief 셰이더 바이너리 에셋 종류입니다(등록은 `ShaderCooker.cpp` 의 `SW_ASSET_TYPE`). 전용 서버 패키지가 빼는 묶음 `ShaderBinary` 다. */
        static constexpr AssetTypeDesc kAssetType{ "ShaderBinary", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, "ShaderBinary" };

        /**
         * @brief 쿠킹 요청 하나의 컴파일 요청입니다(굽기와 쿠킹본 판정이 같은 요청으로 기록을 찾는다).
         * @param enginePolicy 쿠킹 시작에 뜬 엔진 설정 사본
         */
        [[nodiscard]] static ShaderCompileDesc makeCompileDesc( const ShaderSourceID& source, string_view entryPoint, ShaderStage stage, RHIBackend targetFormat,
                                                                const ShaderEnginePolicy& enginePolicy, const vector<string>& listPermutation );
        /**
         * @brief 컴파일 결과 @p compileResult 를 @p outputPath 에 둡니다. 이미 같은 내용이면 다시 쓰지 않습니다(@p outbWritten 은 새로 썼는지).
         * @param desc 그 결과의 컴파일 요청(로그)
         * @return 컴파일이 성공했고 파일이 그 바이트이면 true 입니다. 실패는 로그로 남습니다.
         */
        [[nodiscard]] static bool writeBinary( const ShaderCompileDesc& desc, const ShaderCompileResult& compileResult, const AbsolutePath& outputPath, bool& outbWritten );

        // "무엇을 쿠킹할지"와 "모두 쿠킹"은 여기 없다. 파이프라인 XML 과 패스 종류를 읽는 정책이라 `Dev/Tools/Client/Cook/ShaderBatchCooker` 에 있다.
        // 산출물이 최신인지는 컴파일의 쿠킹 기록(`ShaderCompiler::findCurrentBytecodeHashes`) 하나로 본다 — 최신이면 컴파일은 DDC 적중이라 쿠커가 따로 판정하지 않는다.

        /** @brief 매크로 퍼뮤테이션(문자열 목록)으로 64비트 해시를 계산합니다(퍼뮤테이션이 없으면 0). `makeCompileDefines` 로 푼 뒤 define 판과 같은 해시다(머티리얼 퍼뮤테이션 해시도 이 값에 렌더 칸을 섞는다). */
        static uint64 computePermutationHash( const vector<string>& listPermutation );

        /**
         * @brief define 집합의 정본 글 목록입니다. 컴파일러에 넘기는 `NAME=VALUE` 를 그대로 적어 정렬했고 이름 없는 줄은 뺍니다. 받은 차례와 무관합니다.
         * @details 쿠킹 파일 이름(`computePermutationHash`) · 메모리 캐시 키(`ShaderCacheSubsystem`) · 셰이더 DDC 키가 모두 이것으로 define 을 적는다 — 받은 차례로 적으면
         *          같은 조합이 차례만 달라 헛 미스가 나고 DDC 에 두 벌이 쌓인다. 언리얼도 셰이더 컴파일 환경의 정의를 정렬해 DDC 키를 만든다.
         */
        [[nodiscard]] static vector<string> makeCanonicalDefines( const vector<ShaderMacroDefine>& listDefine );

        /**
         * @brief 같은 바이너리 이름(경로 · 스테이지 · 진입점 · 퍼뮤테이션 해시 16 자리)에 정본 define 이 다른 요청 짝을 찾습니다. 같은 define 의 중복 요청은 짝이 아니다.
         * @details 검사는 일괄 쿠커(`ShaderBatchCooker`) 한 곳에서만 한다 — 팩은 실행 중 바뀌지 않아 로드 때 대조는 두지 않는다(로드마다 비용).
         */
        [[nodiscard]] static vector<BinaryNameCollision> findBinaryNameCollisions( const vector<ShaderCookRequest>& listRequest );

        /** @brief 셰이더 파일 이름, 스테이지, 진입점, 퍼뮤테이션 해시를 조합한 표준 바이너리 파일 이름을 만듭니다. */
        static string computeBinaryFileName( string_view stemLower, ShaderStage stage,
                                             string_view entryPoint, uint64 permutationHash, string_view ext );
        /** @brief 컴파일 요청 @p desc 의 바이너리 파일 이름(확장자 포함)입니다. 로드 · 리플렉션 매니페스트 조회가 쿠커와 같은 이름을 짓는 유일한 길이다. */
        [[nodiscard]] static string computeBinaryFileName( const ShaderCompileDesc& desc );

        /** @brief 타깃 포맷의 바이너리 서브폴더 이름(쿠킹 테이블의 `shader_folder`)입니다. 모르는 값(`Count` · 범위 밖)은 `FatalFormat::reportFatalError` 입니다. */
        static string_view getSubfolderForFormat( RHIBackend format );

        /** @brief 타깃 포맷에 해당하는 확장자(형식 표 `ShaderTargetFormatTable` 의 `_pExtension`)를 반환합니다. 모르는 값은 `FatalFormat::reportFatalError` 입니다. */
        static string_view getExtensionForFormat( RHIBackend format );

        /** @brief 쿠킹 테이블의 셰이더 폴더 이름(`RHIBackendInfo::_pShaderFolder`)으로 RHIBackend 를 역으로 구합니다. 모르는 이름 · 빈 이름이면 비어 있습니다. */
        [[nodiscard]] static optional<RHIBackend> findFormatForSubfolder( string_view subfolder );

    private:
        /** @brief 매크로 퍼뮤테이션(ShaderMacroDefine 목록)으로 64비트 해시를 계산합니다(퍼뮤테이션이 없으면 0). */
        FUNCTION( TestCallable )
        static uint64 computeDefineHash( const vector<ShaderMacroDefine>& listDefine );
        /** @brief 퍼뮤테이션 글 목록을 컴파일러에 넘길 매크로로 풉니다(`ShaderMacroDefine::parse`, 빈 줄은 뺀다). 쿠킹 요청 · 해시 · 정본이 모두 이것을 거친다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static vector<ShaderMacroDefine> makeCompileDefines( const vector<string>& listPermutation );
        /** @brief 글 목록 판 정본입니다(쿠킹 요청의 `_listPermutation`). `makeCompileDefines` 로 푼 뒤 define 판과 같다(`FOO` · `FOO=` 는 `FOO=1`). */
        [[nodiscard]] FUNCTION( TestCallable )
        static vector<string> makeCanonicalPermutation( const vector<string>& listPermutation );
    };
    static_assert( ShaderCooker::hasEveryTargetExtension(), "ShaderCooker::kArrAssetSuffix needs every ShaderTargetFormatTable extension" );
} // namespace sw
