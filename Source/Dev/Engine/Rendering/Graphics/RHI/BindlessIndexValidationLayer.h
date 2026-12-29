/**
 * @file BindlessIndexValidationLayer.h
 * @brief RHI bindless 검사 칸(`RHI::getBindlessIndexValidatorSlot`)을 감싸는 검사 데코레이터입니다. 개발 기능(DevFeature_RHIValidation)이 붙이고 배포에는 들지 않는다.
 * @details 수준은 진단 정책(`RenderDiagnosticsPolicy::_bindlessIndexCheck`)이 정한다 — `-gv_validateBindlessIndex`(Off · DeadIndex(Debug 기본) · TraceAbsent).
 *          같은 자리(패스, 필드, 원소)는 한 번만 남긴다. 기록은 이 겹이 들어 기능을 리로드하면 다시 시작한다(같은 자리를 한 번 더 남길 뿐이다).
 *          언리얼 RHI 검증 층(`FValidationRHI`)의 보고 기록이 검증 객체에 있는 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BindlessIndexValidationLayer
     * @brief 바인드 시점의 bindless 인덱스 생존 · 구조 버퍼 원소 크기 검사와 그 보고입니다. 검사한 뒤 안쪽에도 묻는다(겹이 쌓여도 모두 검사한다).
     * @details 병렬 기록 스레드에서 동시에 불러도 된다(잠금 하나, 문제를 찾았을 때만 잡는다).
     */
    REFLECT( DevReflect )
    class SW_DEV_ENGINE_API BindlessIndexValidationLayer final : public IBindlessIndexValidator
    {
    public:
        REFLECT_BODY( DevReflect );
        explicit BindlessIndexValidationLayer( IBindlessIndexValidator& inner );
        ~BindlessIndexValidationLayer() override;
        BindlessIndexValidationLayer( const BindlessIndexValidationLayer& )            = delete;
        BindlessIndexValidationLayer& operator=( const BindlessIndexValidationLayer& ) = delete;

        bool isEnabled() const override;
        bool validateIndex( const IRHIDevice& device, RHIViewableType space, RHIDescriptorIndex index, const hashed_string& passName, const hashed_string& fieldName, uint32 element ) override;
        void recordAbsent( const hashed_string& passName, const hashed_string& fieldName, uint32 element ) override;
        bool validateStride( const IRHIDevice& device, const hashed_string& passName, const hashed_string& fieldName, uint32 shaderStride, RHIBufferSRVIndex buffer ) override;

        /** @brief 남긴 자리의 저장소입니다(.cpp 에 정의 — 잠금 · 해시 집합이 헤더로 새지 않게). */
        struct State;

    private:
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
        IBindlessIndexValidator* _pInner;
        unique_ptr<State>        _pState;
    };
} // namespace sw
