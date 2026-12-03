/**
 * @file PropertyNameSource.h
 * @brief 이름 칸(`PROPERTY( NameSource = <출처> )` 인 `hashed_string` 칸과 그 `vector`)이 가리키는 이름 표의 등록 줄입니다. 리플렉션 검증과 인스펙터 고르기 목록이 같은 줄을 읽습니다.
 * @details 출처는 데이터 표의 이름 목록이다(충돌 프로필 · 충돌 채널 · 물리 재질 · 2D 정렬 레이어 · 내비 영역). 표를 가진 기능이 자기 개발 전용 소스에 줄 하나를 올리고
 *          (`SW_STATIC_REGISTRATION( propertyNameSource, ::sw::PropertyNameSource, ::sw::PropertyNameSourceRegistrar, … )`), 리플렉션 검증(`ReflectionValidation::validateObject`)이
 *          칸 값이 목록에 있는지 본다. 칸마다 손으로 쓰는 검증 함수와 칸 이름 글을 이 한 곳이 대신한다.
 *          언리얼 `UPROPERTY( meta = ( GetOptions = Fn ) )` 은 고르기 목록만 주고 검증은 `IsDataValid` 에 따로 쓴다. 여기는 줄 하나가 둘을 맡아 목록과 검증이 어긋나지 않는다.
 *          런타임은 모르는 이름을 쓰는 순간에야 로그를 남기므로(그때 하는 일은 출처마다 `_pFallback`), 검증은 생성자 기본값까지 본다(데이터에 적힌 값만 보는 에셋 검증 규칙 `component_reference` 가 못 보는 자리).
 *          빈 이름은 "기본" 이라 보지 않는다. 줄 목록과 검증은 개발 전용 소스(`EngineDev/Reflection/PropertyNameSource.cpp`)라 배포 구성은 짓지 않는다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"

#include "EngineDev/EngineDevAPI.h"

namespace sw
{
    class ValidationContext;

    struct PropertyInfo;
} // namespace sw

namespace sw
{
    /** @struct PropertyNameSource @brief 이름 표 출처 하나의 등록 줄과 그 표입니다(파일 머리말). 줄은 올린 모듈이 소유한다. */
    struct SW_ENGINE_DEV_API PropertyNameSource
    {
        /** @brief 출처의 이름을 표 차례로 @p outListName 에 담습니다(먼저 비운다). */
        using CollectFunction = void ( * )( vector<hashed_string>& outListName );

        static constexpr const utf8* kEntryKind = "Property name source";

        const utf8*     _pName{ nullptr };       ///< `NameSource = ` 에 적는 출처 이름
        const utf8*     _pTableLabel{ nullptr }; ///< 오류 글의 표 이름(`"physics materials (physicssettings.xml)"`)
        const utf8*     _pFallback{ nullptr };   ///< 런타임이 모르는 이름에 하는 일(`"the shape is not created"`) — 오류 글과 고침 설명에 붙는다
        CollectFunction _pCollect{ nullptr };

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pTableLabel != nullptr && _pFallback != nullptr && _pCollect != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). 정적 초기화 · 게임 스레드에서만 만진다. */
        static RegistrationList<const PropertyNameSource>& getEntries();

        /** @brief 출처 @p source 의 이름을 표 차례로 @p outListName 에 담습니다(먼저 비운다). 아는 출처면 true, 모르면 false 이고 목록은 빈다. */
        [[nodiscard]] static bool collectNames( const hashed_string& source, vector<hashed_string>& outListName );
        /**
         * @brief `NameSource` 가 적힌 프로퍼티 @p prop 의 값(@p pInstance 안)이 출처의 표에 있는지 봅니다. 모르는 출처 · 이름 칸이 아닌 형식 · 표에 없는 이름은 오류입니다.
         * @details 한 칸은 이름을 지우는 고침을 함께 적는다(빈 이름의 뜻은 칸마다 다르다 — 재질은 설정 기본 재질, 충돌 프로필은 오류). `ReflectionValidation` 이 엔진 창구 `IPropertyNameCheck` 로 부른다(이 파일의 .cpp 가 건다).
         */
        static void validateProperty( const PropertyInfo& prop, const void* pInstance, ValidationContext& context );
    };

    /** @brief 이름 표 출처 하나를 올리는 정적 등록자입니다(거절된 등록은 내리지 않는다). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( PropertyNameSourceRegistrar, PropertyNameSource );
} // namespace sw
