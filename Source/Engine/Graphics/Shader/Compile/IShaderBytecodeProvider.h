/**
 * @file IShaderBytecodeProvider.h
 * @brief 셰이더 바이트코드 · 리플렉션을 어디서 얻는가(쿠킹본 정책은 팩, 소스 정책은 실행 중 컴파일)를 정하는 공급자입니다. 셰이더 캐시가 기동 때 하나만 겁니다.
 * @details 예전에는 같은 판정이 다섯 곳에 흩어져 있었다 — 캐시 로드 · 매니페스트 조회 · 리플렉션 폴백의 콘텐츠 정책 분기와 "엔진 서비스가 있으면 캐시, 없으면 컴파일러" 분기 둘.
 *          그래서 쿠킹본 정책의 메모리 캐시는 소스 경로가 없어 지문이 늘 0 이었고 한 번도 맞지 않았다. 정책은 실행 중 바뀌지 않으므로 기동 때 고른 구현이 답한다.
 *          상용 엔진: 언리얼은 쿠킹된 빌드가 `FShaderCodeLibrary`(셰이더 라이브러리)에서, 에디터가 셰이더 컴파일 매니저 · DDC 에서 바이트코드를 얻는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"

namespace sw
{
    class ShaderCacheSubsystem;
    struct ShaderReflectionData;

    /**
     * @class IShaderBytecodeProvider
     * @brief 바이트코드 공급자 계약입니다(데이터 없는 인터페이스). 구현은 `CookedShaderBytecodeProvider` · `LiveShaderBytecodeProvider` 둘이고 `ShaderCacheSubsystem::initialize` 가 콘텐츠 정책으로 고른다.
     * @details 스레드 계약: 로드 워커가 동시에 부른다 — 구현은 여러 스레드가 함께 써도 된다.
     */
    class IShaderBytecodeProvider
    {
    public:
        virtual ~IShaderBytecodeProvider() = default;

        /** @brief 메모리 캐시에 없는 요청 @p desc 의 바이트코드를 얻습니다. 실패해도 오류 글을 담은 결과를 돌려줍니다. */
        [[nodiscard]] virtual ShaderCompileResult load( const ShaderCompileDesc& desc ) const = 0;
        /**
         * @brief 메모리 캐시 항목 @p result 가 요청 @p desc 에 지금도 맞으면 true 입니다. 아니면 다시 얻습니다.
         * @details @p desc 는 지금 요청이다 — 그 엔진 설정 사본(`ShaderCompileDesc::_enginePolicy`)이 판정에 들어 설정이 바뀌면 옛 항목이 빗나간다. 로드 워커에서 불려 설정을 직접 읽지 않는다.
         */
        [[nodiscard]] virtual bool isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const = 0;
        /**
         * @brief 요청 @p desc 의 바인딩 리플렉션을 구합니다. 바이트코드와 같은 출처다(섞으면 레이아웃과 바이트코드가 어긋난다). 못 구하면 nullptr 입니다.
         * @details 공급자가 든 한 벌을 나눠 준다(조회마다 베끼지 않는다). 고쳐 써야 하는 쪽만 사본을 뜬다.
         */
        [[nodiscard]] virtual shared_ptr<const ShaderReflectionData> acquireReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const = 0;
    };

    /**
     * @class CookedShaderBytecodeProvider
     * @brief 쿠킹본 정책(배포 · `-cooked-content`)입니다. 바이트코드는 팩의 쿠킹본(`ShaderBinaryLocation`), 리플렉션은 쿠킹된 매니페스트만 읽는다 — 컴파일러가 없다.
     * @details 팩은 실행 중 바뀌지 않으므로 메모리 캐시 항목은 늘 맞다.
     */
    class CookedShaderBytecodeProvider final : public IShaderBytecodeProvider
    {
    public:
        [[nodiscard]] ShaderCompileResult                    load( const ShaderCompileDesc& desc ) const override;
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const override;
        [[nodiscard]] shared_ptr<const ShaderReflectionData> acquireReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const override;
    };

    /**
     * @class LiveShaderBytecodeProvider
     * @brief 소스 정책(개발 실행)입니다. 바이트코드는 실행 중 컴파일(컴파일러가 셰이더 DDC 를 먼저 본다), 리플렉션은 그 바이트코드에서 만든다 — 쿠킹본을 읽지 않는다.
     * @details 메모리 캐시 항목은 그 컴파일의 기록(`CookRecord`)이 새것일 때만 맞다(`ShaderCompiler::isResultCurrent`) — 파일을 고치면 다음 요청이 다시 컴파일한다.
     */
    class LiveShaderBytecodeProvider final : public IShaderBytecodeProvider
    {
    public:
        /** @brief @p bDebugCodegen 은 기동에서 뜬 디버그 코드젠 깃발입니다(`ShaderCacheSubsystem::isLiveDebugCodegen`) — 컴파일 워커가 진단 정책을 직접 읽지 않는다. */
        explicit LiveShaderBytecodeProvider( bool bDebugCodegen );
        ~LiveShaderBytecodeProvider() override;
        [[nodiscard]] ShaderCompileResult                    load( const ShaderCompileDesc& desc ) const override;
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const override;
        [[nodiscard]] shared_ptr<const ShaderReflectionData> acquireReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const override;

    private:
        unique_ptr<ShaderCompileClaims> _pClaims; ///< 글이 같은 요청이 동시에 오면 한 스레드만 컴파일한다(여러 로드 워커가 부른다)
        mutable mutex                   _reflectionMutex;
        /**
         * @brief 바이트코드 해시(`CookRecord::_outputHash`) → 그 바이트코드의 리플렉션입니다. 머티리얼마다 같은 셰이더를 다시 리플렉션하지 않는다.
         * @details 바이트 내용으로 찾으므로 소스를 고쳐 다시 컴파일하면 다른 칸을 본다(낡은 값을 줄 길이 없다). 백엔드마다 바이트코드가 달라 형식은 키에 넣지 않는다.
         */
        mutable unordered_map<uint64, shared_ptr<const ShaderReflectionData>> _mapReflectionByBytecode SW_GUARDED_BY( _reflectionMutex );
        uint8                                                                                          _bDebugCodegen; ///< 실시간 컴파일의 디버그 코드젠(만들 때 받은 사본)
    };
} // namespace sw
