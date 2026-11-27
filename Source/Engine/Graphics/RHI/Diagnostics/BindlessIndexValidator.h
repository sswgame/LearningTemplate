/**
 * @file BindlessIndexValidator.h
 * @brief 셰이더에 넘기기 직전의 bindless 인덱스가 살아 있는 슬롯인지 바인드 시점에 검사합니다(개발 진단용 — 모든 구성에서 컴파일되고 배포는 진단 정책이 상수 기본값(끔)이라 접힌다).
 * @details 해제한 번호나 발급한 적 없는 번호를 셰이더가 읽으면 DX12 와 Vulkan 은 무효 디스크립터를 읽어 디바이스를 잃고, 로그에는
 *          "제출 실패" 한 줄만 남는다. 이 검사는 그 번호를 CPU 에서 미리 잡아 패스 이름, 필드 이름, 값을 오류 로그로 남긴다.
 *          생존 판정은 디바이스(`IRHIDevice::isBindlessIndexLive`)가, 언제 묻고 무엇을 남기는지는 이 클래스가 정한다. 백엔드는 별도 DLL 이라
 *          Engine 의 전역 변수를 읽지 못한다. 수준은 진단 정책(`RenderDiagnosticsPolicy::_bindlessIndexCheck`)이 정한다 — 개발 도구의 `-gv_validateBindlessIndex`(Off · DeadIndex(Debug 기본) · TraceAbsent).
 */
#pragma once
#include "Core/Foundation/BuildConfig.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Foundation/RHIDescriptorIndex.h"

namespace sw
{
    enum class RHIBindlessIndexSpace : uint8;

    class IRHIDevice;

    /** @brief 바인드 시점 검사에 필요한 정보입니다. 묻는 디바이스와 보고에 적을 패스 이름을 담습니다. 디바이스가 nullptr 이면 검사하지 않습니다. */
    struct SW_API BindlessIndexCheckSite
    {
        const IRHIDevice* _pDevice{ nullptr };
        hashed_string     _passName;

        /**
         * @brief @p index 가 `kInvalidDescriptorIndex` 이거나 그 공간에서 살아 있으면 true 입니다. 아니면 한 번 오류 로그를 남기고 false 입니다.
         * @param fieldName 셰이더 쪽 이름(`g_ShadowMapIndex`, `SwMaterials`)이며 로그에 그대로 적힌다
         * @param element   같은 이름의 몇 번째인가(머티리얼 텍스처 서수). 하나뿐이면 0
         */
        bool validate( RHITextureSRVIndex index, const hashed_string& fieldName, uint32 element = 0 ) const;
        bool validate( RHIBufferSRVIndex index, const hashed_string& fieldName, uint32 element = 0 ) const;

    private:
        bool validateInSpace( RHIBindlessIndexSpace space, RHIDescriptorIndex index, const hashed_string& fieldName, uint32 element ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @struct BindlessIndexValidator
     * @brief 바인드 시점의 bindless 인덱스 생존 검사와 그 보고입니다. 같은 위치(패스, 필드, 원소)는 한 번만 남깁니다.
     * @details 병렬 기록 스레드에서 동시에 불러도 된다. 보고 기록은 묻는 디바이스가 든다(`IRHIDevice::getBindlessIndexReportLog`).
     */
    struct SW_API BindlessIndexValidator
    {
        /** @brief 검사가 켜져 있으면(`BindlessIndexCheck::DeadIndex` 이상) true 입니다. 꺼져 있으면 부르는 쪽이 생존 질의 자체를 건너뜁니다. */
        static bool isEnabled();

        /** @brief "없음" 번호가 셰이더로 가는 자리까지 남기는 수준(`BindlessIndexCheck::TraceAbsent`)이면 true 입니다. */
        static bool isTracingAbsent();

        /**
         * @brief 구조 버퍼 슬롯의 셰이더 원소 크기(@p shaderStride, 리플렉션)와 건 버퍼 SRV @p buffer 의 원소 크기가 같으면 true 입니다. 아니면 자리마다 한 번 오류 로그를 남기고 false 입니다.
         * @details 버퍼의 원소 크기는 만든 쪽(`RHIStructuredBuffer::ensureCapacity`)이 디바이스에 적은 값이다(`BindlessIndexReportLog::recordBufferStride`) — 등록하는 쪽이 넘기지 않아
         *          핸들로 건 버퍼(인스턴스 · 배치 · 모프 · 머티리얼)도 검사에서 빠지지 않는다. @p pDevice 가 nullptr 이거나 둘 중 하나라도 0(모름)이면 묻지 않고 true 다. 보고 기록은 @p pDevice 가 든다. 다르면 셰이더가 원소 경계를 어긋나게 읽는다 — DX11 디버그 레이어만 드로우마다 알리고, DX12 루트 SRV · Vulkan · GL 은 조용히 틀린 값을 낸다.
         *          켜짐은 `validate` 와 같다(`isEnabled` — 배포는 접힌다).
         */
        static bool validateStride( const IRHIDevice* pDevice, const hashed_string& passName, const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer );
    };
} // namespace sw

namespace sw
{
    /**
     * @class BindlessIndexReportLog
     * @brief 남긴 bindless 인덱스 보고 자리(패스, 필드, 원소)의 기록입니다. 같은 자리는 한 번만 남긴다. 디바이스가 하나 든다(`IRHIDevice::getBindlessIndexReportLog`).
     * @details 디바이스와 함께 생기고 사라진다 — 프로세스 전역 표였을 때는 백엔드를 바꿔도 앞 장치의 기록이 남았다. 병렬 기록 스레드에서 동시에 불러도 된다(잠금 하나,
     *          죽은 번호를 찾았을 때만 잡는다). 언리얼 RHI 검증 레이어의 보고 기록이 RHI 객체에 있는 자리다.
     */
    class SW_API BindlessIndexReportLog
    {
    public:
        BindlessIndexReportLog();
        ~BindlessIndexReportLog();
        BindlessIndexReportLog( const BindlessIndexReportLog& )            = delete;
        BindlessIndexReportLog& operator=( const BindlessIndexReportLog& ) = delete;

        /**
         * @brief 죽은 번호 하나를 보고합니다. 같은 위치(패스, 필드, 원소)를 처음 볼 때만 로그를 남기고 true 를 돌려줍니다.
         * @details `BindlessIndexCheckSite::validate` 가 생존 질의 뒤에 부른다. 디바이스 없이 보고 규칙만 확인하는 테스트도 이것을 직접 부른다.
         */
        bool report( RHIBindlessIndexSpace space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element );
        /**
         * @brief "없음"(`kInvalidDescriptorIndex`)이 셰이더로 가는 위치 하나를 정보 로그로 남깁니다(`BindlessIndexCheck::TraceAbsent`). 처음 볼 때만 true 입니다.
         * @details 셰이더는 그 번호를 분기로 걸러야 하는데, 드라이버가 디스크립터 읽기를 분기 앞으로 끌어올리면 배열 밖을 읽어 디바이스를 잃는다.
         *          손실이 났을 때 어느 패스와 필드가 후보인지 고르는 데 쓴다.
         */
        bool recordAbsent( const hashed_string& passName, const hashed_string& fieldName, uint32 element );
        /** @brief 구조 버퍼 원소 크기 어긋남 하나를 보고합니다(`BindlessIndexValidator::validateStride`). 같은 자리(패스, 필드)를 처음 볼 때만 오류 로그를 남기고 true 입니다. */
        bool reportStride( const hashed_string& passName, const hashed_string& fieldName, uint32 shaderStride, uint32 bufferStride );
        /** @brief 원소 크기를 적는 구성인가. 크기 대조(`validateStride`)가 배포에서 접히므로 배포 구성은 적지도 않는다. */
        static constexpr bool kRecordsBufferStride = build::kShipping == false;
        /** @brief 구조 버퍼 SRV @p buffer 의 원소 바이트 수를 적습니다. 구조 버퍼를 만드는 한 곳(`RHIStructuredBuffer`)만 부른다. 배포 구성은 빈 인라인 함수다. */
        void recordBufferStride( RHIBufferSRVIndex buffer, uint32 stride )
        {
            if constexpr ( kRecordsBufferStride )
                recordBufferStrideInternal( buffer, stride );
        }
        /** @brief 구조 버퍼 SRV @p buffer 를 놓았습니다 — 번호가 다른 버퍼에 다시 쓰이기 전에 원소 크기를 잊는다. 배포 구성은 빈 인라인 함수다. */
        void removeBufferStride( RHIBufferSRVIndex buffer )
        {
            if constexpr ( kRecordsBufferStride )
                removeBufferStrideInternal( buffer );
        }
        /** @brief 적어 둔 원소 바이트 수입니다. 적지 않은 번호(상수 버퍼 · 구조 버퍼가 아닌 것)면 0 입니다. */
        uint32 getBufferStride( RHIBufferSRVIndex buffer ) const;
        /** @brief 지금까지 원소 크기 어긋남을 남긴 자리 수입니다(테스트와 진단용). */
        uint32 getStrideReportCount() const;
        /** @brief 지금까지 오류 로그를 남긴(죽은 번호) 자리 수입니다(테스트와 진단용). */
        uint32 getReportCount() const;
        /** @brief 지금까지 "없음" 정보 로그를 남긴 자리 수입니다(테스트와 진단용). */
        uint32 getAbsentNoteCount() const;
        /** @brief 남긴 위치 기록(죽은 번호와 없음)을 비웁니다. 같은 위치를 다시 보고하게 됩니다(테스트용). */
        void clear();

        /** @brief 기록의 저장소입니다(.cpp 에 정의 — 잠금 · 해시 집합이 헤더로 새지 않게). */
        struct State;

    private:
        void recordBufferStrideInternal( RHIBufferSRVIndex buffer, uint32 stride );
        void removeBufferStrideInternal( RHIBufferSRVIndex buffer );

    private:
        unique_ptr<State> _pState;
    };
} // namespace sw
