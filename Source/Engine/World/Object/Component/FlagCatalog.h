/**
 * @file FlagCatalog.h
 * @brief 팩 하나의 게임 플래그 선언 파일(`*.flags.xml`)입니다. 읽어서 플래그 선언 표(`FlagRegistry`)에 올립니다.
 * @details `<Flags><Flag name="hasKey"/><Flag name="roomAlarm" lifetime="Room"/><Flag name="metGuide" scope="Player"/></Flags>` 꼴이다. 태그 표(`TagCatalog`)와 같은 꼴이고, 기동 단계 `DeclarationCatalogSubsystem` 이 마운트된 팩의 표를 모아 읽는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /** @brief `<Flag name lifetime scope codeUse>` 입니다. */
    REFLECT()
    struct SW_API FlagCatalogEntryParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY()
        FlagLifetime _lifetime{ FlagLifetime::Permanent }; ///< 적지 않으면 지우지 않는 플래그다
        PROPERTY()
        FlagScope _scope{ FlagScope::World }; ///< 적지 않으면 판에 하나인 플래그다
        PROPERTY()
        hashed_string _codeUse{}; ///< 코드가 이름 글자로 세우거나 읽는 플래그만 적는다(`Read` · `Set` · `ReadSet`). 런타임은 쓰지 않고 짝 검사(`lint feature-refs`)가 읽는다
    };

    /**
     * @class FlagCatalog
     * @brief 읽은 플래그 선언 목록입니다. 읽기는 검사만 하고 올리는 일은 `declareAll` 이 한다(스키마 테스트 · 카탈로그 편집기의 검사 읽기가 표를 바꾸지 않게).
     */
    class SW_API FlagCatalog
    {
    public:
        FlagCatalog();

        /** @brief 에셋 경로의 XML 을 읽습니다. 모르는 요소 · 속성, 이름 없는 줄, 같은 이름 둘은 오류를 남기고 false 이며 표는 비어 있습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief XML 본문을 읽습니다(테스트). 규칙은 `loadFromAsset` 과 같습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceName );
        /**
         * @brief 읽은 플래그를 모두 `FlagRegistry` 에 선언합니다. 실패하면 오류(`FlagCatalog.DeclareFailed`)를 남기고 false 입니다.
         * @param pOutListAdded 있으면 이 표가 새로 더한 플래그(다른 표가 이미 선언한 것은 빼고)를 뒤에 붙인다(`TagCatalog::declareAll` 과 같다).
         */
        [[nodiscard]] bool declareAll( string_view sourceName, vector<FlagName>* pOutListAdded = nullptr ) const;

        size_t getCount() const { return _listEntry.size(); }

    private:
        /** @brief 찾은 루트의 줄을 빈 표에 읽습니다(`DataDocumentUtil::loadAssetDocument` 의 읽기). 오류가 하나라도 있으면 표를 비우고 false 입니다(`TagCatalog::readRoot` 와 같다). */
        [[nodiscard]] bool readRoot( const XMLNode& root, ValidationContext& context );

    private:
        vector<FlagCatalogEntryParams> _listEntry;
    };
} // namespace sw
