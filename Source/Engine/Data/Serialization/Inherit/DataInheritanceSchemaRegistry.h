/**
 * @file DataInheritanceSchemaRegistry.h
 * @brief 손 XML 형식이 부모를 가리킬 수 있게 루트 이름마다 규칙(합치기 스키마 또는 합치기 함수)을 올리는 정적 등록입니다. 팩 쿠커 · 읽기가 루트 이름으로 찾습니다.
 * @details 쿠커가 올리는 모듈은 대상 · 매니페스트마다 달라 모듈의 등록에 기대면 쿠킹 결과가 갈리므로 Engine 만 쓴다. 게임 · 키트의 리플렉션 형식은 적을 것이 없다 — 규칙을 빌드가 선언에서 만든다(`DataInheritanceSchema::findDeclared`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Registry/NamedEntryRegistry.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

namespace sw
{
    /** @brief 루트 이름 하나의 등록 줄입니다. 스키마 함수와 합치기 함수 가운데 하나만 있다(한 루트에 두 규칙은 없다 — 이름이 겹치면 거절한다). */
    struct DataInheritanceSchemaEntry
    {
        /** @brief `SW_DATA_INHERITANCE_SCHEMA` 가 두는 정적 등록자입니다. */
        using AutoRegister = NamedEntryAutoRegister<DataInheritanceSchemaEntry>;

        static constexpr const utf8* kEntryType = "Data inheritance schema";

        const utf8*                         _pRootName;
        DataInheritance::MakeSchemaFunction _pfnMakeSchema;
        DataInheritance::MergeFunction      _pfnMerge;

        constexpr DataInheritanceSchemaEntry( const utf8* pRootName, DataInheritance::MakeSchemaFunction pfnMakeSchema ) noexcept
            : _pRootName{ pRootName }
            , _pfnMakeSchema{ pfnMakeSchema }
            , _pfnMerge{ nullptr }
        {
        }
        constexpr DataInheritanceSchemaEntry( const utf8* pRootName, DataInheritance::MergeFunction pfnMerge ) noexcept
            : _pRootName{ pRootName }
            , _pfnMakeSchema{ nullptr }
            , _pfnMerge{ pfnMerge }
        {
        }

        const utf8* getEntryName() const { return _pRootName; }
        /** @brief 등록 목록입니다(Engine 이미지의 함수 정적 — 다른 TU 의 정적 등록자가 먼저 와도 서 있다). */
        SW_API static LockedRegistrationList<const DataInheritanceSchemaEntry>& getEntries();
    };

    /** @brief 루트 이름 → 규칙 표입니다(대소문자 무시 — XML 원소 이름과 한 규칙). */
    using DataInheritanceSchemaRegistry = NamedEntryRegistry<DataInheritanceSchemaEntry>;
} // namespace sw

/**
 * @brief 루트 이름 @p RootName 의 손 XML 형식이 부모를 가리킬 수 있게 올립니다. 팩 쿠커가 이 규칙으로 펼칩니다.
 * @details @p pFunction 은 칸 규칙을 만드는 함수(`DataInheritance::MakeSchemaFunction`)이거나, 칸 규칙으로 풀리지 않는 형식의 합치기 함수(`DataInheritance::MergeFunction`)입니다.
 *          합치기도 예외 길이 아니다 — 읽기(`AssetComposer::forMerge`)와 팩 쿠커가 같은 함수로 부모 없는 한 벌을 만들고, 런타임은 그 펼친 글만 읽는다.
 */
#define SW_DATA_INHERITANCE_SCHEMA( RootName, pFunction )                                                                                                                                  \
    static_assert( ::sw::string_view( SW_GAME_AUTO_REGISTER_MODULE ) == ::sw::string_view( "Engine" ), "the pack cook cannot see a module's registration - a reflected type needs none" ); \
    SW_STATIC_REGISTRATION( DataInheritanceSchemaEntry, RootName, #RootName, pFunction )
