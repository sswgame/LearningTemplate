/**
 * @file LayoutSchemaMigration.h
 * @brief 스키마 결합형 바이트의 마이그레이션 표입니다(`SW_LAYOUT_SCHEMA_MIGRATION`). 등록하는 .cpp 와 `LayoutSerializer.cpp` 만 읽는다.
 * @details `LayoutSerializer.h` 는 넷 · 롤백 · 상태 헤더 여럿이 읽어 등록 표 헤더를 끌지 않게 여기 따로 둔다.
 */
#pragma once
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

namespace sw
{
    /** @brief 옛 스키마 해시로 쓴 필드 비트(머리 뒤)를 읽어 지금 타입 객체 @p pObject 에 채웁니다. 실패면 그 결과이고, 대상은 임시 사본이라 실패해도 남지 않는다. */
    using LayoutSchemaMigrationFunction = LayoutReadResult ( * )( BitReader& reader, void* pObject );

    /**
     * @struct LayoutSchemaMigration
     * @brief 스키마 결합형 바이트의 마이그레이션 하나 — (타입 정규 이름, 기록된 스키마 해시)의 바이트를 지금 타입으로 읽는 함수입니다(등록 항목).
     * @details 스키마 해시가 다르면 `LayoutSerializer::read` 가 이 표를 보고, 없으면 `SchemaMismatch` 로 거절한다. 같은 (타입, 해시) 두 번 등록은 거절한다.
     *          스키마 결합형은 같은 빌드끼리의 바이트라 보통 마이그레이션이 없다 — 판 사슬(`SW_TYPE_VERSION_PATCH`)이 아니라 해시 하나에서 지금으로 바로 가는 까닭이다
     *          (언리얼 `FRepLayout` 은 같은 빌드만 받고, 옛 데이터는 자기 기술형이 맡는다).
     */
    struct SW_API LayoutSchemaMigration
    {
        static constexpr const utf8* kEntryType = "Layout schema migration";

        const utf8*                   _pTypeFullyQualifiedName; ///< `TypeInfo::_fullyQualifiedName` 과 같은 글
        uint64                        _fromSchemaHash;          ///< 바이트 머리에 적힌 옛 스키마 해시
        LayoutSchemaMigrationFunction _pFunction;

        /** @brief 목록 이름 `<타입>:<해시>` 입니다. 같은 (타입, 해시) 두 번 등록은 목록이 겹친 이름으로 거절한다(정적 초기화라 이름 풀을 쓰지 않는다). */
        string getEntryName() const;
        bool   isEntryValid() const { return _pTypeFullyQualifiedName != nullptr && _pTypeFullyQualifiedName[0] != '\0' && _pFunction != nullptr; }
        /** @brief 등록 목록입니다(등록 순서). Engine 이미지의 함수 정적이라 게임 모듈이 바뀌어도 남는다. */
        static RegistrationList<const LayoutSchemaMigration>& getEntries();

        /** @brief (타입, 해시)의 마이그레이션입니다. 없으면 nullptr 입니다. */
        [[nodiscard]] static const LayoutSchemaMigration* find( const hashed_string& typeFullyQualifiedName, uint64 fromSchemaHash );
    };

    /** @brief `SW_LAYOUT_SCHEMA_MIGRATION` 이 두는 정적 등록자입니다(거절된 등록은 내리지 않는다). */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( LayoutSchemaMigrationAutoRegister, LayoutSchemaMigration );
} // namespace sw

/** @brief 타입 @p typeFullyQualifiedName(글)의 옛 스키마 해시 @p fromSchemaHash 바이트를 읽는 마이그레이션 @p pFunction(`LayoutSchemaMigrationFunction`)을 등록합니다(.cpp 의 파일 범위, `namespace sw` 안). */
#define SW_LAYOUT_SCHEMA_MIGRATION( id, typeFullyQualifiedName, fromSchemaHash, pFunction ) SW_STATIC_REGISTRATION( layoutSchemaMigration, ::sw::LayoutSchemaMigration, ::sw::LayoutSchemaMigrationAutoRegister, id, typeFullyQualifiedName, fromSchemaHash, pFunction )
