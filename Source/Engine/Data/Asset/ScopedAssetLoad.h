/**
 * @file ScopedAssetLoad.h
 * @brief 에셋 로드 한 번의 측정(`ScopedAssetLoad`)과 그 기록을 받는 창구(`IAssetLoadListener`)입니다. 로더가 IO · 해석 · GPU 올리기 시간, 바이트, 동기 · 비동기를 잰다.
 * @details 표 · 가장 느린 로드 · 보고는 개발 도구 `Dev/Tools/Profiling/AssetLoadProfilerSubsystem` 이 들고 이 칸에 건다. 배포 구성은 칸이 비어 범위가 시계를 읽지 않는다.
 *          언리얼 Insights 의 LoadTimeProfiler(패키지마다 IO · 직렬화 시간) · 유니티 프로파일러의 Loading 마커와 같은 자리입니다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 로드 한 번의 단계입니다. 단계를 나눌 수 없는 로더(파일을 읽으며 해석한다)는 `IO` 하나에 모두 적습니다. */
    ENUM()
    enum class AssetLoadPhase : uint8
    {
        IO = 0, ///< 파일 · 팩에서 바이트를 읽는다
        Decode, ///< 바이트를 객체로 푼다(XML · 메시 · 텍스처 머리)
        Upload, ///< GPU 자원을 만들고 올린다
        Count,
    };

    /** @brief 로드 한 번의 기록입니다. */
    struct SW_API AssetLoadRecord
    {
        string                            _path{};
        hashed_string                     _type{}; ///< "Texture" · "Mesh" · "Material" · "Prefab" · "Scene" …
        EnumArray<AssetLoadPhase, uint64> _arrPhaseNanos{};
        uint64                            _bytes{ 0 };
        uint8                             _bAsync{ SW_FALSE }; ///< 워커 스레드에서 읽었다(스트리밍 · 비동기 씬)
        uint8                             _bSucceeded{ SW_TRUE };

        uint64 computeTotalNanoseconds() const;
    };

    /**
     * @class IAssetLoadListener
     * @brief 에셋 로드 기록을 받는 창구입니다. 로드 워커 · 렌더 스레드 · 게임 스레드 어디서든 불린다.
     */
    class SW_API IAssetLoadListener
    {
    public:
        virtual ~IAssetLoadListener() = default;
        using DevService              = build::PresentInDev<IAssetLoadListener>; ///< 거는 쪽이 개발 도구뿐이라 배포는 조회도 없다

        /** @brief 기록을 받는지입니다(어느 스레드에서든 부른다). 아니면 `ScopedAssetLoad` 가 시계를 읽지 않는다. */
        [[nodiscard]] virtual bool isRecording() const = 0;
        /** @brief 로드 한 번을 받습니다. */
        virtual void submit( const AssetLoadRecord& record ) = 0;
        /** @brief 부른 스레드에서 끝난 동기 로드(`TaskExecutionThread::CallingThread`) 하나를 받습니다. */
        virtual void recordSyncLoad( const utf8* pType, string_view path, uint64 elapsedNanoseconds ) = 0;
        /** @brief 씬 갱신(컴포넌트 틱 · 프레임 시스템)이 도는 동안인지를 받습니다(게임 스레드 — `Engine::Frame::tickActiveScene`). */
        virtual void setSceneUpdateActive( bool bActive ) = 0;

        SW_SUBSYSTEM_SLOT( IAssetLoadListener, Optional, HostOnly );
    };

    /**
     * @class ScopedAssetLoad
     * @brief 로드 한 번을 측정합니다. 열 때 `IO` 단계가 시작되고, `beginPhase` 가 앞 단계를 닫고 다음을 열며, 닫힐 때 마지막 단계를 닫고 기록을 넘긴다.
     * @code
     *     ScopedAssetLoad scope( "Texture", path );
     *     // 파일 읽기
     *     scope.beginPhase( AssetLoadPhase::Upload );
     *     // GPU 올리기
     *     scope.setBytes( byteCount );
     *     scope.setSucceeded();
     * @endcode
     *          메인 스레드가 아닌 곳에서 열리면 비동기로 적는다. 받는 쪽이 없거나 꺼져 있으면 시계를 읽지 않는다.
     */
    class SW_API ScopedAssetLoad
    {
    public:
        ScopedAssetLoad( const utf8* pType, string_view path );
        ~ScopedAssetLoad();

        ScopedAssetLoad( const ScopedAssetLoad& )            = delete;
        ScopedAssetLoad& operator=( const ScopedAssetLoad& ) = delete;

        void beginPhase( AssetLoadPhase phase );
        void setBytes( uint64 bytes ) { _record._bytes = bytes; }
        /** @brief 로드가 성공했습니다. 부르지 않고 닫히면 실패로 적힌다(실패 길마다 적지 않아도 된다). */
        void setSucceeded() { _record._bSucceeded = SW_TRUE; }

    private:
        IAssetLoadListener*  _pListener; ///< 받는 쪽이 없으면(배포 구성 · 엔진 범위를 세우지 않는 호스트) nullptr — 이 범위는 아무것도 재지 않는다
        AssetLoadRecord      _record;
        MonotonicNanoseconds _phaseStart;
        AssetLoadPhase       _phase;
        uint8                _bActive;
    };
} // namespace sw
