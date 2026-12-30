/**
 * @file ShaderCooker.h
 * @brief 쿠킹한 셰이더 바이너리의 이름 · 폴더 · 확장자 규칙입니다. 무엇을 어떻게 굽는지는 개발 도구(`Dev/Tools/Cook/ShaderCookRequest` · `Dev/Tools/Client/Cook/ShaderBatchCooker`)가 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct ShaderCooker
     * @brief HLSL 소스를 타깃 백엔드(DXIL, SPIR-V, DXBC) 쿠킹 산출물의 이름 · 폴더 · 확장자와 퍼뮤테이션 정본을 짓는 규칙입니다. 굽는 쪽(개발 도구)과 읽는 쪽(런타임)이 함께 쓴다.
     */
    REFLECT( DevReflect )
    struct SW_API ShaderCooker
    {
        REFLECT_BODY( DevReflect );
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

        // "무엇을 쿠킹할지"와 "모두 쿠킹"은 여기 없다. 개발 구성만 쓰는 정책이라 `Dev/Tools/Cook/ShaderCookRequest` · `Dev/Tools/Client/Cook/ShaderBatchCooker` 에 있다.
        // 산출물이 최신인지는 컴파일의 쿠킹 기록(`ShaderCompiler::findCurrentBytecodeHashes`) 하나로 본다 — 최신이면 컴파일은 DDC 적중이라 쿠커가 따로 판정하지 않는다.

        /** @brief 매크로 퍼뮤테이션(문자열 목록)으로 64비트 해시를 계산합니다(퍼뮤테이션이 없으면 0). `makeCompileDefines` 로 푼 뒤 define 판과 같은 해시다(머티리얼 퍼뮤테이션 해시도 이 값에 렌더 칸을 섞는다). */
        static uint64 computePermutationHash( const vector<string>& listPermutation );

        /**
         * @brief define 집합의 정본 글 목록입니다. 컴파일러에 넘기는 `NAME=VALUE` 를 그대로 적어 정렬했고 이름 없는 줄은 뺍니다. 받은 차례와 무관합니다.
         * @details 쿠킹 파일 이름(`computePermutationHash`) · 메모리 캐시 키(`ShaderCacheSubsystem`) · 셰이더 DDC 키가 모두 이것으로 define 을 적는다 — 받은 차례로 적으면
         *          같은 조합이 차례만 달라 헛 미스가 나고 DDC 에 두 벌이 쌓인다. 언리얼도 셰이더 컴파일 환경의 정의를 정렬해 DDC 키를 만든다.
         */
        [[nodiscard]] static vector<string> makeCanonicalDefines( const vector<ShaderMacroDefine>& listDefine );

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
        /** @brief 퍼뮤테이션 글 목록을 컴파일러에 넘길 매크로로 풉니다(`ShaderMacroDefine::parse`, 빈 줄은 뺀다). */
        [[nodiscard]] FUNCTION( TestCallable )
        static vector<ShaderMacroDefine> makeCompileDefines( const vector<string>& listPermutation );
    };
    static_assert( ShaderCooker::hasEveryTargetExtension(), "ShaderCooker::kArrAssetSuffix needs every ShaderTargetFormatTable extension" );
} // namespace sw
