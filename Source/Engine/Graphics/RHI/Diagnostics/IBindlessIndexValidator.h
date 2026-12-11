/**
 * @file IBindlessIndexValidator.h
 * @brief 셰이더에 넘기기 직전의 bindless 인덱스 · 구조 버퍼 원소 크기를 바인드 시점에 검사하는 칸입니다. 런타임은 검사하지 않는 바탕만 들고, 검사는 개발 기능이 데코레이터로 붙인다.
 * @details 해제한 번호나 발급한 적 없는 번호를 셰이더가 읽으면 DX12 와 Vulkan 은 무효 디스크립터를 읽어 디바이스를 잃고, 로그에는 "제출 실패" 한 줄만 남는다.
 *          검사(`BindlessIndexValidationLayer`, EngineDev)는 그 번호를 CPU 에서 미리 잡아 패스 이름, 필드 이름, 값을 오류 로그로 남긴다. 생존 판정은 디바이스
 *          (`IRHIDevice::isBindlessIndexLive`)가 한다. 칸(`RHI::getBindlessIndexValidatorSlot`)은 백엔드를 바꿔도 남아 개발 기능이 다시 붙지 않아도 된다.
 *          언리얼 RHI 검증 층(`FValidationRHI`, `-rhivalidation`)이 RHI 를 감싸는 자리다. 다만 전체 RHI 를 감싸지 않고 바인드 검사 입구 하나만 감싼다 — 기록 경로의
 *          모든 호출이 간접 호출을 하나 더 타지 않게 한다. 디버그 이름 · 이벤트 표지는 백엔드 네이티브 호출(SetName · PIX · vkSetDebugUtilsObjectName · glObjectLabel)로
 *          끝나 데코레이터로 옮기지 않고 RHI 에 둔다(언리얼 `SetResourceName` · `SCOPED_DRAW_EVENT`, Godot `set_resource_name` 과 같은 자리).
 *          프레임 단위 렌더 검사(`IRenderDebugChecks`)와 합치지 않는다. 그쪽은 렌더러가 프레임마다 한 번 부르는 정적 만들기 함수이고, 이쪽은 병렬 기록 워커가 바인드마다 부른다.
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/RHIDescriptorIndex.h"

namespace sw
{
    enum class RHIBindlessIndexSpace : uint8;

    class IRHIDevice;

    /**
     * @class IBindlessIndexValidator
     * @brief 바인드 시점 bindless 검사의 입구입니다. 데코레이터는 안쪽을 받아 같은 입구를 구현한다(`DecoratorSlot`).
     * @details 병렬 기록 스레드에서 동시에 부른다 — 구현은 스레드 안전해야 한다.
     */
    class SW_API IBindlessIndexValidator
    {
    public:
        virtual ~IBindlessIndexValidator() = default;

        /** @brief 검사가 켜져 있으면 true 입니다. 꺼져 있으면 부르는 쪽이 생존 질의 자체를 건너뜁니다. */
        virtual bool isEnabled() const = 0;
        /**
         * @brief @p index 가 `kInvalidDescriptorIndex` 이거나 @p device 의 그 공간에서 살아 있으면 true 입니다. 아니면 자리마다 한 번 오류 로그를 남기고 false 입니다.
         * @param fieldName 셰이더 쪽 이름(`g_ShadowMapIndex`, `SwMaterials`)이며 로그에 그대로 적힌다
         * @param element   같은 이름의 몇 번째인가(머티리얼 텍스처 서수). 하나뿐이면 0
         */
        virtual bool validateIndex( const IRHIDevice& device, RHIBindlessIndexSpace space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName,
                                    uint32 element ) = 0;
        /** @brief "없음"(`kInvalidDescriptorIndex`)이 셰이더로 가는 자리 하나를 알립니다. 셰이더가 분기로 거르지 않으면 디바이스 손실 후보다. */
        virtual void recordAbsent( const hashed_string& passName, const hashed_string& fieldName, uint32 element ) = 0;
        /**
         * @brief 구조 버퍼 슬롯의 셰이더 원소 크기(@p shaderStride, 리플렉션)와 @p device 가 적어 둔 버퍼 SRV @p buffer 의 원소 크기가 같거나 모르면 true 입니다.
         * @details 다르면 셰이더가 원소 경계를 어긋나게 읽는다 — DX11 디버그 레이어만 드로우마다 알리고, DX12 루트 SRV · Vulkan · GL 은 조용히 틀린 값을 낸다.
         */
        virtual bool validateStride( const IRHIDevice& device, const hashed_string& passName, const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer ) = 0;
    };

    /**
     * @class BindlessIndexValidatorBase
     * @brief 검사하지 않는 바탕입니다. 배포 구성과 개발 기능이 붙지 않은 실행이 이것만 쓴다. 상태가 없어 칸을 든 쪽(`RHI`)이 하나씩 든다.
     */
    class SW_API BindlessIndexValidatorBase final : public IBindlessIndexValidator
    {
    public:
        bool isEnabled() const override { return false; }
        bool validateIndex( const IRHIDevice& device, RHIBindlessIndexSpace space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element ) override;
        void recordAbsent( const hashed_string& passName, const hashed_string& fieldName, uint32 element ) override;
        bool validateStride( const IRHIDevice& device, const hashed_string& passName, const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer ) override;
    };

    /** @brief 바인드 시점 검사의 자리입니다. 묻는 디바이스와 보고에 적을 패스 이름을 담습니다. 디바이스가 nullptr 이거나 칸이 걸리지 않았으면(테스트 목) 검사하지 않습니다. */
    struct SW_API BindlessIndexCheckSite
    {
        const IRHIDevice* _pDevice{ nullptr };
        hashed_string     _passName;

        /** @brief 디바이스가 있고 검사가 붙어 켜져 있으면 true 입니다. 바인드 묶음마다 한 번 묻는다. */
        bool isEnabled() const;
        /** @brief @p index 가 없음이거나 살아 있으면 true 입니다(`IBindlessIndexValidator::validateIndex`). */
        bool validate( RHITextureSRVIndex index, const hashed_string& fieldName, uint32 element = 0 ) const;
        bool validate( RHIBufferSRVIndex index, const hashed_string& fieldName, uint32 element = 0 ) const;
        /** @brief 구조 버퍼 원소 크기 대조입니다(`IBindlessIndexValidator::validateStride`). */
        bool validateStride( const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer ) const;
        /** @brief 디바이스에 걸린 검사 칸의 지금 사슬입니다. 디바이스나 칸이 없으면 nullptr 입니다. */
        IBindlessIndexValidator* findValidator() const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class RHIBufferStrideTable
     * @brief 구조 버퍼 SRV 의 원소 바이트 수 표입니다. 디바이스가 하나 든다(`IRHIDevice::getBufferStrideTable`).
     * @details 구조 버퍼를 만드는 한 곳(`RHIStructuredBuffer`)이 적고 놓을 때 지운다. 검사가 개발 기능으로 늦게 붙어도 그 전에 만든 버퍼의 크기를 알도록 기록은 디바이스에 둔다.
     *          크기 대조가 개발 구성에만 붙으므로 배포 구성은 적지도 않는다(빈 인라인 함수, 찾기는 0). 병렬 기록 스레드가 바인드마다 읽어 공유 잠금으로 읽는다.
     */
    class SW_API RHIBufferStrideTable
    {
    public:
        RHIBufferStrideTable();
        ~RHIBufferStrideTable();
        RHIBufferStrideTable( const RHIBufferStrideTable& )            = delete;
        RHIBufferStrideTable& operator=( const RHIBufferStrideTable& ) = delete;

        /** @brief 원소 크기를 적는 구성인가. */
        static constexpr bool kRecordsBufferStride = build::kShipping == false;
        /** @brief 구조 버퍼 SRV @p buffer 의 원소 바이트 수를 적습니다. */
        void record( RHIBufferSRVIndex buffer, uint32 stride )
        {
            if constexpr ( kRecordsBufferStride )
                recordInternal( buffer, stride );
        }
        /** @brief 구조 버퍼 SRV @p buffer 를 놓았습니다 — 번호가 다른 버퍼에 다시 쓰이기 전에 원소 크기를 잊는다. */
        void remove( RHIBufferSRVIndex buffer )
        {
            if constexpr ( kRecordsBufferStride )
                removeInternal( buffer );
        }
        /** @brief 적어 둔 원소 바이트 수입니다. 적지 않은 번호(상수 버퍼 · 구조 버퍼가 아닌 것)면 0 입니다. */
        uint32 find( RHIBufferSRVIndex buffer ) const;

        /** @brief 표의 저장소입니다(.cpp 에 정의 — 잠금 · 해시 표가 헤더로 새지 않게). */
        struct State;

    private:
        void recordInternal( RHIBufferSRVIndex buffer, uint32 stride );
        void removeInternal( RHIBufferSRVIndex buffer );

    private:
        unique_ptr<State> _pState;
    };
} // namespace sw
