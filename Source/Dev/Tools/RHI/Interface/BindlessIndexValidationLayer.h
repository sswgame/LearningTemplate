/**
 * @file BindlessIndexValidationLayer.h
 * @brief 셰이더에 넘기는 bindless 번호 · 구조 버퍼 원소 크기의 검사와 그 보고입니다. 엔진의 알림 창구(`IShaderResourceSink`)에 이 모듈이 기동 때 겁니다. 배포에는 들지 않는다.
 * @details 해제한 번호나 발급한 적 없는 번호를 셰이더가 읽으면 DX12 와 Vulkan 은 무효 디스크립터를 읽어 디바이스를 잃고, 로그에는 "제출 실패" 한 줄만 남는다. 그 번호를
 *          CPU 에서 미리 잡아 패스 이름, 필드 이름, 값을 남긴다. 검사는 검증 개발 기능(`DevFeature_RHIValidation`)이 붙은 동안만 하고(`setActive`), 수준은
 *          `-gv_validateBindlessIndex` 가 정한다. 원소 크기 표는 꺼져 있어도 적는다 — 늦게 켜도 그 전에 만든 버퍼를 본다. 거는 것이 핫 리로드하는 기능 DLL 이 아니라
 *          이 모듈이라 기능을 리로드해도 표와 보고 기록이 남는다. 같은 자리(패스, 필드, 원소)는 한 번만 남긴다.
 *          언리얼 RHI 검증 층(`FValidationRHI`, `-rhivalidation`)의 자리다. 디버그 이름 · 이벤트 표지는 백엔드 네이티브 호출로 끝나 RHI 에 둔다(언리얼 `SetResourceName`).
 *          프레임 단위 렌더 검사(`IRenderFrameValidator`)와 합치지 않는다 — 그쪽은 렌더러가 프레임마다 한 번 부르고, 이쪽은 병렬 기록 워커가 바인드마다 부른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/IShaderResourceSink.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class RHIViewableType : uint8;

    /**
     * @enum BindlessIndexCheck
     * @brief 셰이더에 넘기기 직전의 bindless 인덱스 검사 수준입니다. 뒤의 수준은 앞의 것을 포함한다.
     */
    ENUM()
    enum class BindlessIndexCheck : uint8
    {
        Off,         ///< 검사하지 않는다
        DeadIndex,   ///< 죽은 번호를 오류로 남긴다
        TraceAbsent, ///< 죽은 번호와 "없음"(kInvalidDescriptorIndex)이 셰이더로 가는 자리(정보)까지 남긴다
    };

    /**
     * @class BindlessIndexValidationLayer
     * @brief 바인드 시점의 bindless 인덱스 생존 · 구조 버퍼 원소 크기 검사와 그 보고입니다.
     * @details 병렬 기록 스레드에서 동시에 불러도 된다(생존은 잠금 없이 보고, 보고 기록은 문제를 찾았을 때만 잠근다).
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API BindlessIndexValidationLayer final : public IShaderResourceSink
    {
    public:
        REFLECT_BODY( DevReflect );
        BindlessIndexValidationLayer();
        ~BindlessIndexValidationLayer() override;
        BindlessIndexValidationLayer( const BindlessIndexValidationLayer& )            = delete;
        BindlessIndexValidationLayer& operator=( const BindlessIndexValidationLayer& ) = delete;

        /** @brief 창구에 걸린 하나입니다. 테스트는 자기 것을 따로 만든다. */
        static BindlessIndexValidationLayer& get();
        /** @brief 검사 · 보고를 켜고 끕니다. 처음은 꺼져 있다. */
        void setActive( bool bActive ) { _bActive.store( bActive, std::memory_order_release ); }
        /** @brief 검사 · 보고가 켜져 있으면 true 입니다. */
        bool isActive() const { return _bActive.load( std::memory_order_acquire ); }

        void onStructuredViewCreated( const IRHIDevice& device, RHIBufferSRVIndex buffer, uint32 elementSize ) override;
        void onStructuredViewReleased( const IRHIDevice& device, RHIBufferSRVIndex buffer ) override;
        void onShaderTextureIndex( const IRHIDevice& device, RHITextureSRVIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element ) override;
        void onShaderBufferIndex( const IRHIDevice& device, RHIBufferSRVIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element ) override;
        void onShaderElementSize( const IRHIDevice& device, RHIBufferSRVIndex buffer, uint32 shaderElementSize, const hashed_string& passName, const hashed_string& fieldName ) override;

        /** @brief 원소 크기 표와 남긴 자리의 저장소입니다(.cpp 에 정의 — 잠금 · 해시 표가 헤더로 새지 않게). */
        struct State;

    private:
        /** @brief @p index 가 그 공간에서 죽었으면 자리마다 한 번 오류를, 없음이면 `TraceAbsent` 에서 한 번 정보를 남깁니다. */
        void reportIndex( const IRHIDevice& device, RHIViewableType space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element );

        /** @brief 지금까지 오류 로그를 남긴(죽은 번호) 자리 수입니다(테스트 · 개발 명령). */
        FUNCTION( TestCallable )
        uint32 getReportCount() const;
        /** @brief 지금까지 "없음" 정보 로그를 남긴 자리 수입니다. */
        FUNCTION( TestCallable )
        uint32 getAbsentNoteCount() const;
        /** @brief 지금까지 원소 크기 어긋남을 남긴 자리 수입니다. */
        FUNCTION( TestCallable )
        uint32 getStrideReportCount() const;

    private:
        unique_ptr<State> _pState;
        atomic<bool>      _bActive{ false };
    };
} // namespace sw
