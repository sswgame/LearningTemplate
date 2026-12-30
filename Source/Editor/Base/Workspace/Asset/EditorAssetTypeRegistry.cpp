#include "pch.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetImportRules.h"
#include "Dev/Tools/Cook/CookSourceRules.h"

#include "Editor/Base/Asset/EditorImporterRegistration.h"
#include "Editor/Base/Workspace/Asset/EditorAssetPathSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetCookPath.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

namespace sw::editor
{
    namespace
    {
        using AssetTypeList = NamedEntryRegistry<EditorAssetTypeRegistration>;

        /** @brief 규칙 하나가 경로에 맞은 결과입니다. 맞지 않으면 `_pRule` 이 nullptr 입니다. */
        struct RuleMatch
        {
            const EditorAssetTypeRegistration*            _pType{ nullptr };
            const EditorAssetTypeRegistration::MatchRule* _pRule{ nullptr };
            size_t                                        _suffixLength{ 0 }; ///< 맞은 접미사의 길이. 같은 우선순위에서 긴 쪽이 이긴다
        };

        struct EditorAssetTypeRegistryInternal
        {
            /** @brief 에디터가 여는 접미사의 역할인지 반환합니다. 쿠킹본 이름(`Cooked` · `CookedAlias`)은 에셋으로 열지 않습니다. */
            static bool isOpenableRole( AssetSuffixRole role ) { return role == AssetSuffixRole::Plain || role == AssetSuffixRole::CookSource; }

            /**
             * @brief 규칙 하나의 접미사를 하나씩 @p func 에 넘깁니다. 쿠킹 규칙과 엔진 종류 규칙은 엔진 정의에서 가져옵니다(정적 문자열).
             * @details 판정 · 패널 매핑 · 감시 확장자 · 임포트 확장자가 모두 이 순회 하나로 접미사를 읽는다. 목록을 규칙마다 만들어 두지 않는다.
             */
            template <typename Func>
            static void forEachRuleSuffix( const EditorAssetTypeRegistration::MatchRule& rule, Func&& func )
            {
                if ( rule._mode == EditorAssetMatchMode::CookableSource )
                {
                    vector<string_view> listSuffix{};
                    CookSourceRules::appendSourceSuffixes( *rule._pEngineType, listSuffix );
                    for ( const string_view suffix : listSuffix )
                    {
                        func( suffix );
                    }
                    return;
                }
                if ( rule._mode == EditorAssetMatchMode::EngineType )
                {
                    const AssetTypeDesc& type = *rule._pEngineType;
                    for ( uint32 suffixIndex = 0; suffixIndex < type._suffixCount; ++suffixIndex )
                    {
                        if ( isOpenableRole( type._pSuffix[suffixIndex]._role ) )
                            func( type._pSuffix[suffixIndex]._text );
                    }
                    return;
                }
                if ( rule._mode == EditorAssetMatchMode::ImportSource )
                {
                    AssetImportRules{ ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules() }.forEachSourceExtension( rule._importSourceFolder, func );
                    return;
                }
                for ( uint32 index = 0; index < rule._suffixCount; ++index )
                {
                    func( rule._pSuffix[index] );
                }
            }

            /** @brief 규칙이 경로에 맞으면 맞은 접미사의 길이를, 아니면 0 을 반환합니다. 쿠킹 규칙은 경로 길이를 씁니다(우선순위가 이미 가장 앞이다). */
            static size_t matchRule( const EditorAssetTypeRegistration::MatchRule& rule, string_view path )
            {
                if ( rule._mode == EditorAssetMatchMode::CookableSource )
                    return AssetCookPath::isCookableSource( path, *rule._pEngineType ) ? path.size() : 0;

                size_t matchedLength{ 0 };
                forEachRuleSuffix( rule, [&]( string_view suffix )
                {
                    const bool bExtension = rule._mode == EditorAssetMatchMode::Extension || rule._mode == EditorAssetMatchMode::ImportSource;
                    const bool bMatched   = bExtension ? PathUtil::hasExtension( path, suffix ) : StringUtil::endsWith( path, suffix, TextCase::IgnoreCase );
                    if ( bMatched && suffix.size() > matchedLength )
                        matchedLength = suffix.size();
                } );
                if ( matchedLength == 0 )
                    return 0;
                if ( rule._pfnAcceptPath != nullptr && rule._pfnAcceptPath( path ) == false )
                    return 0;
                return matchedLength;
            }

            /** @brief @p candidate 가 @p best 보다 앞서면 true 입니다. 우선순위 → 접미사 길이 → 종류 순서(먼저 본 것) 차례입니다. */
            static bool isBetterMatch( const EditorAssetTypeRegistration::MatchRule& candidate, size_t candidateLength, const RuleMatch& best )
            {
                if ( best._pRule == nullptr )
                    return true;
                if ( candidate._priority != best._pRule->_priority )
                    return candidate._priority < best._pRule->_priority;
                return candidateLength > best._suffixLength;
            }

            /** @brief 경로에 가장 앞서 맞는 규칙을 찾습니다. 맞는 것이 없으면 빈 결과입니다. */
            static RuleMatch findBestMatch( string_view path )
            {
                RuleMatch best{};
                if ( path.empty() )
                    return best;
                const uint32 typeCount = AssetTypeList::getCount();
                for ( uint32 typeIndex = 0; typeIndex < typeCount; ++typeIndex )
                {
                    const EditorAssetTypeRegistration& registration = AssetTypeList::getAt( typeIndex );
                    for ( const EditorAssetTypeRegistration::MatchRule& rule : registration._listRule )
                    {
                        // 이길 수 없는 규칙은 경로를 보지 않는다 — 우선순위가 뒤인 규칙이 대부분이다.
                        if ( best._pRule != nullptr && rule._priority > best._pRule->_priority )
                            continue;
                        const size_t matchedLength = matchRule( rule, path );
                        if ( matchedLength == 0 || isBetterMatch( rule, matchedLength, best ) == false )
                            continue;
                        best = RuleMatch{ &registration, &rule, matchedLength };
                    }
                }
                return best;
            }

            /** @brief 종류의 규칙 하나에라도 맞으면 true 입니다. */
            static bool matchesAnyRule( const EditorAssetTypeRegistration& registration, string_view path )
            {
                return ContainerUtil::containsIf( registration._listRule, [&]( const EditorAssetTypeRegistration::MatchRule& rule )
                { return matchRule( rule, path ) != 0; } );
            }

            static bool containsSuffix( const vector<string>& listSuffix, string_view suffix )
            {
                return ContainerUtil::containsIf( listSuffix, [&]( const string& existing )
                { return StringUtil::equals( existing, suffix, TextCase::IgnoreCase ); } );
            }

            /** @brief 규칙 하나의 접미사를 중복 없이 @p outListSuffix 에 추가합니다. */
            static void appendUniqueRuleSuffixes( const EditorAssetTypeRegistration::MatchRule& rule, vector<string>& outListSuffix )
            {
                forEachRuleSuffix( rule, [&]( string_view suffix )
                {
                    if ( containsSuffix( outListSuffix, suffix ) == false )
                        outListSuffix.push_back( string{ suffix } );
                } );
            }

            /** @brief 규칙의 다시 읽는 길입니다. 임포트하는 원본이면 그 원본 폴더의 임포터(`EditorImporterRegistration`)를 워커 임포터로 채운다 — 임포트하는 것이 리로드다. */
            static AssetReloadRoute makeReloadRoute( const EditorAssetTypeRegistration::MatchRule& rule )
            {
                AssetReloadRoute                        route     = rule._reload;
                const EditorImporterRegistration* const pImporter = EditorImporterRegistration::findBySourceFolder( rule._importSourceFolder );
                if ( pImporter != nullptr )
                    route._pfnImportBatch = pImporter->_pfnImportChanged;
                return route;
            }

            /** @brief 핫 리로드 대상 규칙(캐시나 임포터가 있다)이면 true 입니다. */
            static bool isReloadable( const EditorAssetTypeRegistration::MatchRule& rule )
            {
                const AssetReloadRoute route = makeReloadRoute( rule );
                return route._pCacheTypeName != nullptr || route._pfnImportSource != nullptr || route._pfnImportBatch != nullptr;
            }
        };
    } // namespace

    EditorAssetTypeRegistration::MatchRule EditorAssetTypeRegistration::MatchRule::engineType( const AssetTypeDesc& def, const AssetReloadRoute& reload )
    {
        MatchRule rule{};
        rule._mode        = EditorAssetMatchMode::EngineType;
        rule._priority    = EditorAssetMatchPriority::Suffix;
        rule._pEngineType = &def;
        rule._reload      = reload;
        return rule;
    }

    EditorAssetTypeRegistration::MatchRule EditorAssetTypeRegistration::MatchRule::cookableSource( const AssetTypeDesc& def, const AssetReloadRoute& reload )
    {
        MatchRule rule{};
        rule._mode        = EditorAssetMatchMode::CookableSource;
        rule._priority    = EditorAssetMatchPriority::Path;
        rule._pEngineType = &def;
        rule._reload      = reload;
        return rule;
    }

    EditorAssetTypeRegistration::MatchRule EditorAssetTypeRegistration::MatchRule::suffixes( EditorAssetMatchMode mode, const string_view* pSuffix, uint32 count, EditorAssetMatchPriority priority, const AssetReloadRoute& reload )
    {
        SW_LOG_ASSERT( mode == EditorAssetMatchMode::EndsWith || mode == EditorAssetMatchMode::Extension, "suffix rules are EndsWith or Extension" );
        SW_LOG_ASSERT( pSuffix != nullptr && count > 0, "a suffix rule needs at least one suffix" );
        MatchRule rule{};
        rule._mode        = mode;
        rule._priority    = priority;
        rule._pSuffix     = pSuffix;
        rule._suffixCount = pSuffix != nullptr ? count : 0; // 단언은 기록만 하고 지나간다 — 널 목록이면 순회(`forEachRuleSuffix`)가 읽지 않게 0 개로 둔다
        rule._reload      = reload;
        return rule;
    }

    EditorAssetTypeRegistration::MatchRule EditorAssetTypeRegistration::MatchRule::importSource( string_view sourceFolder, EditorAssetMatchPriority priority, const AssetReloadRoute& reload )
    {
        MatchRule rule{};
        rule._mode               = EditorAssetMatchMode::ImportSource;
        rule._priority           = priority;
        rule._importSourceFolder = sourceFolder;
        rule._reload             = reload;
        return rule;
    }

    bool EditorAssetTypeRegistry::matches( const EditorAssetType& type, string_view path )
    {
        if ( path.empty() )
            return false;
        const EditorAssetTypeRegistration* pRegistration = findTypeInfo( type );
        return pRegistration != nullptr && EditorAssetTypeRegistryInternal::matchesAnyRule( *pRegistration, path );
    }

    bool EditorAssetTypeRegistry::matches( const EditorAssetType& type, const utf8* pPath )
    {
        if ( pPath == nullptr )
            return false;
        return matches( type, string_view{ pPath } );
    }

    bool EditorAssetTypeRegistry::matchesOther( string_view path )
    {
        if ( path.empty() )
            return false;
        const uint32 typeCount = AssetTypeList::getCount();
        for ( uint32 typeIndex = 0; typeIndex < typeCount; ++typeIndex )
        {
            const EditorAssetTypeRegistration& registration = AssetTypeList::getAt( typeIndex );
            if ( registration._bOtherExcluded && EditorAssetTypeRegistryInternal::matchesAnyRule( registration, path ) )
                return false;
        }
        return true;
    }

    const EditorAssetTypeRegistration* EditorAssetTypeRegistry::findTypeInfoForPath( string_view path )
    {
        return EditorAssetTypeRegistryInternal::findBestMatch( path )._pType;
    }

    EditorAssetType EditorAssetTypeRegistry::findType( string_view path )
    {
        const EditorAssetTypeRegistration* pRegistration = findTypeInfoForPath( path );
        return pRegistration != nullptr ? pRegistration->getType() : EditorAssetType{};
    }

    const EditorAssetTypeRegistration* EditorAssetTypeRegistry::findTypeInfo( const EditorAssetType& type )
    {
        if ( type.isUnknown() )
            return nullptr;
        return AssetTypeList::find( type.getID() );
    }

    uint32 EditorAssetTypeRegistry::getTypeCount()
    {
        return AssetTypeList::getCount();
    }

    const EditorAssetTypeRegistration& EditorAssetTypeRegistry::getTypeAt( uint32 index )
    {
        return AssetTypeList::getAt( index );
    }

    uint32 EditorAssetTypeRegistry::getGeneration()
    {
        return AssetTypeList::getList().getGeneration();
    }

    const utf8* EditorAssetTypeRegistry::getPanelTitle( const EditorAssetType& type )
    {
        const EditorAssetTypeRegistration* pRegistration = findTypeInfo( type );
        const bool                         bHasPanel     = pRegistration != nullptr && pRegistration->_pPanelTitle != nullptr;
        return bHasPanel ? pRegistration->_pPanelTitle : "";
    }

    EditorAssetType EditorAssetTypeRegistry::findPanelTypeForPath( string_view assetPath )
    {
        if ( assetPath.empty() )
            return EditorAssetType{};

        // 자리로 정해진 종류(높이장 원본 `raw/<x>/heightfields/*.png`)에 창이 없으면 확장자만 같은 종류의 창을 열지 않는다. 그 창은 이 파일을 문서로 받지 않아 빈 채로 뜬다.
        const RuleMatch owner               = EditorAssetTypeRegistryInternal::findBestMatch( assetPath );
        const bool      bPlacedWithoutPanel = owner._pRule != nullptr && owner._pRule->_priority == EditorAssetMatchPriority::Path && owner._pType->_pPanelTitle == nullptr;
        if ( bPlacedWithoutPanel )
            return EditorAssetType{};

        // 가장 긴 접미사가 이긴다. `.animgraph.xml` 이 `.json` 보다 구체적이다. 전용 패널이 있는 종류의 접미사만 본다.
        size_t                             bestLength{ 0 };
        const EditorAssetTypeRegistration* pBest{ nullptr };
        const uint32                       typeCount = AssetTypeList::getCount();
        for ( uint32 typeIndex = 0; typeIndex < typeCount; ++typeIndex )
        {
            const EditorAssetTypeRegistration& registration = AssetTypeList::getAt( typeIndex );
            if ( registration._pPanelTitle == nullptr )
                continue;
            for ( const EditorAssetTypeRegistration::MatchRule& rule : registration._listRule )
            {
                EditorAssetTypeRegistryInternal::forEachRuleSuffix( rule, [&]( string_view suffix )
                {
                    if ( suffix.size() <= bestLength || StringUtil::endsWith( assetPath, suffix, TextCase::IgnoreCase ) == false )
                        return;
                    bestLength = suffix.size();
                    pBest      = &registration;
                } );
            }
        }
        return pBest != nullptr ? pBest->getType() : EditorAssetType{};
    }

    void EditorAssetTypeRegistry::collectBrowserFilters( vector<EditorAssetBrowserFilter>& outListFilter )
    {
        outListFilter.clear();
        outListFilter.push_back( EditorAssetBrowserFilter{ "All", EditorAssetType{}, false } );
        const uint32 typeCount = AssetTypeList::getCount();
        for ( uint32 typeIndex = 0; typeIndex < typeCount; ++typeIndex )
        {
            const EditorAssetTypeRegistration& registration = AssetTypeList::getAt( typeIndex );
            outListFilter.push_back( EditorAssetBrowserFilter{ registration._pBrowserLabel, registration.getType(), false } );
        }
        outListFilter.push_back( EditorAssetBrowserFilter{ "Other", EditorAssetType{}, true } );
    }

    void EditorAssetTypeRegistry::collectNewAssetTemplates( vector<const EditorNewAssetTemplate*>& outListTemplate )
    {
        outListTemplate.clear();
        const uint32 typeCount = AssetTypeList::getCount();
        for ( uint32 typeIndex = 0; typeIndex < typeCount; ++typeIndex )
        {
            const EditorAssetTypeRegistration& registration = AssetTypeList::getAt( typeIndex );
            if ( registration._pNewAssetTemplate != nullptr )
                outListTemplate.push_back( registration._pNewAssetTemplate );
        }
    }

    const IEditorAssetTypeActions* EditorAssetTypeRegistry::findActionsForPath( string_view path )
    {
        const EditorAssetTypeRegistration* pRegistration = findTypeInfoForPath( path );
        return pRegistration != nullptr ? pRegistration->_pActions : nullptr;
    }

    AssetReloadRoute EditorAssetTypeRegistry::findReloadRoute( string_view path )
    {
        // 판정과 같은 규칙이 이긴다. 이미지는 SpriteClip 이미지 규칙보다 앞선 Texture 규칙으로 간다.
        const RuleMatch best = EditorAssetTypeRegistryInternal::findBestMatch( path );
        return best._pRule != nullptr ? EditorAssetTypeRegistryInternal::makeReloadRoute( *best._pRule ) : AssetReloadRoute{};
    }

    void EditorAssetTypeRegistry::appendReloadableSuffixes( vector<string>& outListSuffix )
    {
        const uint32 typeCount = AssetTypeList::getCount();
        for ( uint32 typeIndex = 0; typeIndex < typeCount; ++typeIndex )
        {
            const EditorAssetTypeRegistration& registration = AssetTypeList::getAt( typeIndex );
            for ( const EditorAssetTypeRegistration::MatchRule& rule : registration._listRule )
            {
                if ( EditorAssetTypeRegistryInternal::isReloadable( rule ) )
                    EditorAssetTypeRegistryInternal::appendUniqueRuleSuffixes( rule, outListSuffix );
            }
        }
    }

    void EditorAssetTypeRegistry::appendSuffixes( const EditorAssetType& type, vector<string>& outListSuffix )
    {
        const EditorAssetTypeRegistration* pRegistration = findTypeInfo( type );
        if ( pRegistration == nullptr )
            return;
        for ( const EditorAssetTypeRegistration::MatchRule& rule : pRegistration->_listRule )
        {
            EditorAssetTypeRegistryInternal::appendUniqueRuleSuffixes( rule, outListSuffix );
        }
    }

    void EditorAssetTypeRegistry::appendImportExtensions( vector<string>& outListExtension )
    {
        const uint32 typeCount = AssetTypeList::getCount();
        for ( uint32 typeIndex = 0; typeIndex < typeCount; ++typeIndex )
        {
            const EditorAssetTypeRegistration& registration = AssetTypeList::getAt( typeIndex );
            if ( registration._bImportable == false )
                continue;
            for ( const EditorAssetTypeRegistration::MatchRule& rule : registration._listRule )
            {
                EditorAssetTypeRegistryInternal::appendUniqueRuleSuffixes( rule, outListExtension );
            }
        }
        if ( EditorAssetTypeRegistryInternal::containsSuffix( outListExtension, ".json" ) == false )
            outListExtension.push_back( ".json" );
        if ( EditorAssetTypeRegistryInternal::containsSuffix( outListExtension, ".txt" ) == false )
            outListExtension.push_back( ".txt" );
    }

    string_view EditorAssetTypeRegistry::matchingFocusedPath( const EditorAssetType& type )
    {
        const string& focused = editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().getFocusedAssetPath();
        if ( matches( type, focused ) == false )
            return {};
        return focused;
    }

    bool EditorAssetTypeRegistry::syncWorkspaceFocusKey( string& inoutLastKey, uint64 extraToken )
    {
        string scanKey = editor::EditorSubsystem::getSubsystem<EditorAssetPathSubsystem>().getFocusedAssetPath();
        scanKey += '|';
        scanKey += to_string( extraToken );
        if ( scanKey == inoutLastKey )
            return false;
        inoutLastKey = std::move( scanKey );
        return true;
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorAssetTypeRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
