/**
 * @file FlagTable.h
 * @brief 팩 하나의 게임 플래그 선언 파일(`<팩>/data/flags.xml`)입니다. 읽어서 플래그 선언 표(`FlagRegistry`)에 올립니다.
 * @details `<Flags><Flag name="hasKey"/></Flags>` 꼴이다. 태그 표(`TagTable`)와 같은 꼴이고, 기동 단계 `DeclarationTableSubsystem` 이 마운트된 팩의 표를 모아 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Behavior/FlagName.h"
#include "Engine/Content/AssetID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /** @brief `<Flag name>` 입니다. */
    REFLECT()
    struct SW_API FlagTableEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
    };

    /**
     * @class FlagTable
     * @brief 읽은 플래그 선언 목록입니다. 읽기는 검사만 하고 올리는 일은 `declareAll` 이 한다(스키마 테스트 · 카탈로그 편집기의 검사 읽기가 표를 바꾸지 않게).
     */
    class SW_API FlagTable
    {
    public:
        FlagTable();

        /** @brief 에셋 경로의 XML 을 읽습니다. 모르는 요소 · 속성, 이름 없는 줄, 같은 이름 둘은 오류를 남기고 false 이며 표는 비어 있습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief XML 본문을 읽습니다(테스트). 규칙은 `loadFromAsset` 과 같습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /**
         * @brief 읽은 플래그를 모두 `FlagRegistry` 에 선언합니다. 실패하면 오류(`FlagTable.DeclareFailed`)를 남기고 false 입니다.
         * @param pOutListAdded 있으면 이 표가 새로 더한 플래그(다른 표가 이미 선언한 것은 빼고)를 뒤에 붙인다(`TagTable::declareAll` 과 같다).
         */
        [[nodiscard]] bool declareAll( string_view sourceName, vector<FlagName>* pOutListAdded = nullptr ) const;

        size_t getCount() const { return _listName.size(); }

    private:
        /** @brief 루트를 찾았으면(@p bRootFound) 표를 새로 읽고 @p context 를 알립니다. 오류가 하나라도 있으면 표를 비우고 false 입니다(`TagTable::readRoot` 와 같다). */
        [[nodiscard]] bool readRoot( bool bRootFound, const XMLNode& root, ValidationContext& context );

    private:
        vector<hashed_string> _listName;
    };
} // namespace sw
