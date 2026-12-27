/**
 * @file IShaderBytecodeProvider.h
 * @brief 셰이더 바이트코드 · 리플렉션을 어디서 얻는가(쿠킹본 정책은 팩, 소스 정책은 실행 중 컴파일)를 정하는 공급자입니다. 셰이더 캐시가 기동 때 하나만 겁니다.
 * @details 예전에는 같은 판정이 다섯 곳에 흩어져 있었다 — 캐시 로드 · 매니페스트 조회 · 리플렉션 폴백의 콘텐츠 정책 분기와 "엔진 서비스가 있으면 캐시, 없으면 컴파일러" 분기 둘.
 *          그래서 쿠킹본 정책의 메모리 캐시는 소스 경로가 없어 지문이 늘 0 이었고 한 번도 맞지 않았다. 정책은 실행 중 바뀌지 않으므로 기동 때 고른 구현이 답한다.
 *          상용 엔진: 언리얼은 쿠킹된 빌드가 `FShaderCodeLibrary`(셰이더 라이브러리)에서, 에디터가 셰이더 컴파일 매니저 · DDC 에서 바이트코드를 얻는다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"

namespace sw
{
    class ShaderCacheSubsystem;
    class ShaderCompileSession;
    struct ShaderReflectionData;

    /**
     * @class IShaderBytecodeProvider
     * @brief 바이트코드 공급자 계약입니다(데이터 없는 인터페이스). 구현은 `CookedShaderBytecodeProvider` · `RuntimeShaderBytecodeProvider` 둘이고 `ShaderCacheSubsystem::initialize` 가 콘텐츠 정책으로 고른다.
     * @details 스레드 계약: 로드 워커가 동시에 부른다 — 구현은 여러 스레드가 함께 써도 된다.
     */
    class IShaderBytecodeProvider
    {
    public:
        virtual ~IShaderBytecodeProvider() = default;

        /** @brief 메모리 캐시에 없는 요청 @p desc 의 구워 둔 바이트코드를 얻습니다. 컴파일하지 않습니다. 실패해도 오류 글을 담은 결과를 돌려줍니다. */
        [[nodiscard]] virtual ShaderCompileResult load( const ShaderCompileDesc& desc ) const = 0;
        /** @brief 사용자가 고친 소스의 요청 @p desc 를 지금 소스로 얻습니다(없으면 컴파일한다). 컴파일러가 없는 공급자는 `load` 와 같습니다. */
        [[nodiscard]] virtual ShaderCompileResult compile( const ShaderCompileKey& /*key*/, const ShaderCompileDesc& desc ) const { return load( desc ); }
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
     * @class RuntimeShaderBytecodeProvider
     * @brief 소스 정책(개발 실행)입니다. 바이트코드는 셰이더 DDC 에 구워 둔 것(`load`)이고 사용자가 고친 소스만 컴파일한다(`compile`). 리플렉션은 그 바이트코드에서 만든다 — 쿠킹본을 읽지 않는다.
     * @details 메모리 캐시 항목은 그 컴파일의 기록(`CookRecord`)이 새것일 때만 맞다(`ShaderCompiler::isResultCurrent`) — 파일을 고치면 다음 요청이 DDC 를 다시 본다.
     *          새것인지 보려고 기록의 include 를 하나씩 찾고 도장을 보는 일(적중 한 번에 약 1 ms)과 DDC 적중 로드가 소스 · 헤더를 다시 읽는 일을 요청마다 하지 않도록,
     *          요청들이 입력의 지금 해시 · 풀린 소스를 세션(`ShaderCompileSession`) 하나로 함께 본다. 세션은 시간 창(`kSessionSpan`)이 지나거나 이 프로세스가 파일을 쓰면(`ContentHash::getWriteSerial`)
     *          새로 짓는다 — 이 프로세스의 쓰기(재컴파일 · 저장)는 바로 보이고, 바깥 편집기가 고친 헤더는 한 창 안에 보인다(핫 리로드의 파일 감시는 이 길과 따로 재컴파일한다).
     *          언리얼 셰이더 컴파일의 include 글 캐시 · 유니티 캐싱 전처리기가 한 묶음 동안 파일을 한 번만 읽는 것과 같은 자리다.
     */
    class RuntimeShaderBytecodeProvider final : public IShaderBytecodeProvider
    {
    public:
        /**
         * @brief 세션을 새로 짓는 간격입니다. 바깥 도구가 고친 헤더가 메모리 적중 판정에 보이기까지의 상한이다(이 프로세스가 쓴 파일은 곧바로 보인다).
         * @note shortcut: 바깥 편집기의 헤더 수정은 최대 한 창 늦게 보인다(그 사이 적중은 옛 바이트코드), 파일 감시 없이 시각 비교만 한다 — 셰이더 핫 리로드의 재컴파일이 이 창과 무관하게 느껴져야 하면 감시 이벤트로 세션을 버린다.
         */
        static constexpr Duration kSessionSpan = Duration::fromMilliseconds( 500 );

        /**
         * @brief @p bDebugCodegen 은 기동에서 뜬 디버그 코드젠 깃발입니다(`ShaderCacheSubsystem::isRuntimeDebugCodegen`) — 컴파일 워커가 진단 정책을 직접 읽지 않는다.
         * @param sessionSpan 세션을 새로 짓는 간격입니다(운영은 `kSessionSpan`, 테스트는 시계에 기대지 않게 아주 길거나 0 으로 정한다).
         */
        RuntimeShaderBytecodeProvider( bool bDebugCodegen, Duration sessionSpan );
        ~RuntimeShaderBytecodeProvider() override;
        [[nodiscard]] ShaderCompileResult                    load( const ShaderCompileDesc& desc ) const override;
        [[nodiscard]] ShaderCompileResult                    compile( const ShaderCompileKey& key, const ShaderCompileDesc& desc ) const override;
        [[nodiscard]] bool                                   isCurrent( const ShaderCompileResult& result, const ShaderCompileDesc& desc ) const override;
        [[nodiscard]] shared_ptr<const ShaderReflectionData> acquireReflection( ShaderCacheSubsystem& cache, const ShaderCompileDesc& desc ) const override;

    private:
        /** @brief 지금 쓸 세션입니다. 낡았으면 새로 짓는다(받은 쪽이 쥐는 동안 다른 스레드가 갈아도 안전하다). */
        [[nodiscard]] shared_ptr<ShaderCompileSession> acquireSession() const SW_EXCLUDES_LOCK( _sessionMutex );
        /** @brief 지금 든 세션이 @p writeSerial 시점 이후로 낡지 않았으면 true 입니다. */
        [[nodiscard]] bool isSessionUsable( uint64 writeSerial ) const SW_REQUIRES_LOCK( _sessionMutex );

    private:
        unique_ptr<ShaderCompileClaims>                    _pClaims; ///< 글이 같은 요청이 동시에 오면 한 스레드만 컴파일한다(여러 로드 워커가 부른다)
        const Duration                                     _sessionSpan;
        mutable mutex                                      _sessionMutex;
        mutable shared_ptr<ShaderCompileSession> _pSession SW_GUARDED_BY( _sessionMutex );
        mutable Stopwatch _sessionAge                      SW_GUARDED_BY( _sessionMutex ); ///< 세션을 지은 뒤 지난 시간
        mutable uint64 _sessionWriteSerial                 SW_GUARDED_BY( _sessionMutex ); ///< 세션을 지을 때의 `ContentHash::getWriteSerial`
        mutable mutex                                      _reflectionMutex;
        /**
         * @brief 바이트코드 해시(`CookRecord::_outputHash`) → 그 바이트코드의 리플렉션입니다. 머티리얼마다 같은 셰이더를 다시 리플렉션하지 않는다.
         * @details 바이트 내용으로 찾으므로 소스를 고쳐 다시 컴파일하면 다른 칸을 본다(낡은 값을 줄 길이 없다). 백엔드마다 바이트코드가 달라 형식은 키에 넣지 않는다.
         */
        mutable unordered_map<uint64, shared_ptr<const ShaderReflectionData>> _mapReflectionByBytecode SW_GUARDED_BY( _reflectionMutex );
        uint8                                                                                          _bDebugCodegen; ///< 실시간 컴파일의 디버그 코드젠(만들 때 받은 사본)
    };
} // namespace sw
