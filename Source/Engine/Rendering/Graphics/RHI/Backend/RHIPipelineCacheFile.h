/**
 * @file RHIPipelineCacheFile.h
 * @brief 드라이버 파이프라인 캐시(Vulkan `VkPipelineCache` · D3D12 `ID3D12PipelineLibrary` · OpenGL 프로그램 바이너리)의 디스크 파일 하나입니다 — 파일 이름, 주기 저장, 종료 저장의 규칙을 백엔드가 함께 씁니다.
 * @details 언리얼 `FVulkanPipelineCacheFile` · D3D12 드라이버 PSO 캐시 자리다. 캐시 객체는 백엔드가 가지고, 이 형식은 바이트를 언제 어디에 쓰는지만 안다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Task/TaskHandle.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/FormatDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <initializer_list>

namespace sw
{
    struct RHICompiledShaderStage;

    /** @brief 캐시 전체를 바이트로 냅니다(워커 · 종료 스레드에서 불린다). 내지 못하면 오류를 남기고 false 입니다. */
    using RHIPipelineCacheSerializeDelegate = Delegate<bool( vector<uint8>& outBytes )>;

    /**
     * @class RHIPipelineCacheFile
     * @brief 파이프라인 캐시 파일 하나입니다. 파일 머리말 참고. 렌더 스레드에서 쓰고, 디스크를 쓰는 일은 워커가 한다(종료 저장은 부른 스레드).
     * @details 캐시 데이터의 머리는 만든 장치를 적고, 다른 장치 · 드라이버는 그 데이터를 버리고 빈 캐시로 시작한다(Vulkan 명세 `vkCreatePipelineCache`, D3D12 `CreatePipelineLibrary`).
     *          파일이 하나뿐이면 하드웨어 → software(lavapipe · WARP) → 하드웨어 실행이 하드웨어 캐시를 매번 덮어 처음부터 다시 만든다 — 장치 · 드라이버마다 파일을 가른다.
     */
    REFLECT( DevReflect )
    class SW_API RHIPipelineCacheFile
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief `ProcessRoots::_cache` 아래의 상대 경로입니다(`ShaderCacheSubsystem/<prefix>_<vendor>_<device>_<driver>.bin`, 16 진). 드라이버 판은 64 비트다(D3D12 UMD 판). */
        static string makeRelativePath( string_view prefix, uint32 vendorID, uint32 deviceID, uint64 driverVersion );

        RHIPipelineCacheFile();
        RHIPipelineCacheFile( const RHIPipelineCacheFile& )            = delete;
        RHIPipelineCacheFile& operator=( const RHIPipelineCacheFile& ) = delete;

        /**
         * @brief 파일을 정하고 지금 내용을 읽습니다(없거나 못 읽으면 빈 바이트 — 파이프라인을 다시 만들 뿐이다). 장치를 만들 때 한 번 부릅니다.
         * @param saveInterval 주기 저장 간격(`RHIDeviceDesc::_pipelineCacheSaveInterval`, 0 보다 크다).
         * @param serialize 캐시를 바이트로 내는 함수입니다. `saveAndClose` · `closeWithoutSaving` 이 끝날 때까지 부를 수 있어야 한다.
         */
        void open( const AbsolutePath& path, Duration saveInterval, RHIPipelineCacheSerializeDelegate serialize, vector<uint8>& outBytes );
        /** @brief 지난 저장 뒤로 주기가 지났으면 true 입니다 — 이때만 캐시 크기를 묻습니다(`saveIfDue`). */
        bool isIntervalPassed() const;
        /**
         * @brief 주기가 지났고 캐시(@p cacheBytes)가 자랐으면 워커에 저장을 맡깁니다(실행 중에 죽어도 주기 앞까지의 컴파일이 남는다). 프레임 시작이 부른다.
         * @details 캐시 데이터를 뜨고 디스크를 읽고 쓰는 일은 렌더 스레드에서 하지 않는다 — 캐시가 클수록 그 프레임이 늦는다. 서비스(작업 풀)가 없는 도구는 종료 저장만 한다.
         */
        void saveIfDue( uint64 cacheBytes );
        /**
         * @brief 주기와 상관없이 지금 이 스레드에서 쓰고 열어 둡니다(앱이 배경으로 갈 때 — 그 뒤 OS 가 프로세스를 죽이면 종료 저장이 돌지 않는다). 열지 않았으면 아무것도 하지 않습니다.
         * @details `saveIfDue` 와 겹치지 않게 부릅니다 — 렌더 스레드가 쉬는 동안(`IRHIDevice::savePipelineCache`).
         */
        void saveNow();
        /** @brief 맡긴 저장을 기다린 뒤 마지막으로 한 번 쓰고 닫습니다. 캐시 객체를 지우기 전에 부릅니다. 열지 않았으면 아무것도 하지 않습니다. */
        void saveAndClose();
        /** @brief 맡긴 저장을 기다린 뒤 쓰지 않고 닫습니다. 캐시를 낼 수 없을 때(장치를 잃었다) `saveAndClose` 대신 부릅니다 — 기다리지 않고 캐시 객체를 지우면 워커가 지운 객체를 읽는다. */
        void closeWithoutSaving();

    private:
        /** @brief 워커에 맡긴 저장이 끝날 때까지 기다립니다. 닫는 두 길이 함께 쓴다. */
        void waitForPendingSave();
        /** @brief 캐시를 디스크에 씁니다. 디스크의 바이트와 같으면 쓰지 않습니다. */
        void write();
        /** @brief 파일을 열었으면 true 입니다. */
        bool isOpen() const { return _serialize.isBound(); }

        /**
         * @brief 주기 저장을 할 때인지 봅니다. 지난 저장(@p lastSave) 뒤로 주기(@p interval)가 지났고, 캐시 크기가 지난 저장 때와 다르면 true 입니다.
         * @details 크기만 묻는 것은 싸다. 새 파이프라인이 없으면 크기가 같아 디스크를 건드리지 않는다 — 쓰는 길은 바이트를 비교한다.
         */
        FUNCTION( TestCallable )
        static constexpr bool isPeriodicSaveDue( MonotonicNanoseconds now, MonotonicNanoseconds lastSave, Duration interval, uint64 cacheBytes, uint64 lastSavedBytes )
        {
            return interval > Duration::zero() && now - lastSave >= interval && cacheBytes != lastSavedBytes;
        }

    private:
        AbsolutePath                      _path;
        RHIPipelineCacheSerializeDelegate _serialize;
        Duration                          _saveInterval;
        MonotonicNanoseconds              _lastSave;       ///< 지난 저장(또는 읽기) 시각
        uint64                            _lastSavedBytes; ///< 지난 저장(또는 읽기) 때의 캐시 크기
        TaskGroupHandle                   _saveTaskGroup;  ///< 주기 저장 태스크(닫기 전에 기다린다)
    };

    /**
     * @class RHIProgramBinaryTable
     * @brief 드라이버가 낸 프로그램 바이너리 표(키 → 형식 · 바이트)와 그 파일 바이트입니다. 드라이버에 캐시 객체가 없는 OpenGL 이 쓴다.
     * @details 언리얼 `OpenGLProgramBinaryCache` · Godot `ShaderGLES3` 셰이더 캐시 자리다. GL 호출이 없어 주기 저장 워커가 `serialize` 를 부른다.
     *          드라이버가 거절한 바이너리는 백엔드가 지우고 소스(SPIR-V)에서 다시 만든다 — 드라이버 · 하드웨어가 바뀌면 거절하는 것이 명세의 정상 경로다
     *          (https://registry.khronos.org/OpenGL/extensions/ARB/ARB_get_program_binary.txt).
     */
    class SW_API RHIProgramBinaryTable
    {
    public:
        static constexpr FormatDesc kFormat{ "SWGP" };
        /**
         * @brief 담는 바이너리 바이트의 상한입니다. 셰이더가 바뀔 때마다 옛 키가 남아 파일이 끝없이 크지 않게 한다.
         * @details shortcut: 넘으면 통째로 비운다(다음 실행이 다시 채운다). 셰이더 판 하나가 상한에 가까워지면 LRU 로 바꾼다.
         */
        static constexpr uint64 kDefaultMaxBytes = 256 * constant::memory::kBytesPerMegabyte;

        /** @brief 드라이버 하나의 키입니다(GL 의 `GL_VENDOR` · `GL_RENDERER` · `GL_VERSION`). 드라이버 판이 바뀌면 값이 바뀐다. */
        static uint64 computeDriverHash( string_view vendor, string_view renderer, string_view version );
        /**
         * @brief 프로그램 하나의 키입니다. 드라이버 키와 스테이지마다의 진입점 · 바이트코드를 접는다(소스 · define 은 바이트코드에 들어 있다).
         * @param listStage 스테이지 칸을 늘 같은 차례로 준다(없는 스테이지는 빈 채로) — 차례가 곧 스테이지 종류다.
         */
        static uint64 computeProgramKey( uint64 driverHash, std::initializer_list<const RHICompiledShaderStage*> listStage );

        explicit RHIProgramBinaryTable( uint64 maxBytes = kDefaultMaxBytes );
        RHIProgramBinaryTable( const RHIProgramBinaryTable& )            = delete;
        RHIProgramBinaryTable& operator=( const RHIProgramBinaryTable& ) = delete;

        /**
         * @brief 표를 비우고 `serialize` 가 낸 바이트를 읽습니다. 빈 바이트와 다른 드라이버의 파일은 빈 표이고 성공이다.
         * @return 머리 · 길이 · 해시가 맞지 않으면 까닭이고 표는 빈다.
         */
        [[nodiscard]] expected<void> load( const vector<uint8>& bytes, uint64 driverHash );
        /** @brief 표를 파일 바이트로 냅니다. 같은 내용은 같은 바이트다(키 순서). 비었으면 false 입니다. */
        [[nodiscard]] bool serialize( uint64 driverHash, vector<uint8>& outBytes ) const;

        /** @brief @p key 의 바이너리를 내줍니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryGet( uint64 key, uint32& outBinaryFormat, vector<uint8>& outBinary ) const;
        /** @brief @p key 에 바이너리를 넣거나 바꿉니다. 빈 바이너리와 상한보다 큰 바이너리는 넣지 않습니다. */
        void store( uint64 key, uint32 binaryFormat, vector<uint8> binary );
        /** @brief @p key 를 지웁니다(드라이버가 거절한 바이너리). */
        void remove( uint64 key );
        /** @brief 담은 바이너리 바이트 합입니다(주기 저장 판정). */
        uint64 getByteCount() const;

    private:
        struct Entry
        {
            vector<uint8> _binary;
            uint32        _binaryFormat{ 0 };
        };

        /** @brief 항목을 넣습니다(잠금을 쥔 쪽이 부른다). */
        void storeLocked( uint64 key, uint32 binaryFormat, vector<uint8>&& binary ) SW_REQUIRES_LOCK( _mutex );

    private:
        mutable mutex                _mutex;
        map<uint64, Entry> _mapEntry SW_GUARDED_BY( _mutex );
        uint64 _byteCount            SW_GUARDED_BY( _mutex );
        uint64                       _maxBytes;
    };
} // namespace sw
