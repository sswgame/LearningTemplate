#include "pch.h"

#include "Engine/Content/AssetTypeRegistry.h"

#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/IAssetKindSource.h"

namespace sw
{
    namespace
    {
        struct AssetTypeRegistryInternal
        {
            using TypeList = RegistrationList<const AssetTypeDef>;

            /** @brief 받지 못한 등록입니다(`getTypes` 의 잠금 안에서만 만진다. 겹친 이름 · 접미사, 점 없는 접미사, JSON 으로 그대로 읽는 접미사). 까닭은 `collectProblems` 가 목록과 견줘 다시 낸다. 문장을 들고 있지 않는다. */
            static SW_DEFINE_REGISTRATION_LIST( getRejected, const AssetTypeDef, "AssetTypeRejected" )

                /**
                 * @brief 올린 종류 목록의 저장소입니다(이름 · 대소문자 무시). `getTypes` 로만 연다.
                 * @details 공용 `RegistrationList` 라 핫 리로드가 올리는 교체 이미지가 같은 이름을 대체하고, 옛 이미지가 내려가면 옛 등록이 돌아온다. 접미사 찾기는 이 목록을 그대로
                 *          훑는다(종류는 백 개 안팎이라 따로 색인을 두지 않는다).
                 */
                static SW_DEFINE_LOCKED_REGISTRATION_LIST( getTypeStorage, const AssetTypeDef, "AssetTypeRegistry", RegistrationOrder::Insertion, true, TextCase::IgnoreCase )

                /**
                 * @brief 올린 종류 목록입니다. 자기 잠금을 든 목록이라 `withLock` 안에서만 만진다.
                 * @details 거절 목록을 이 목록보다 먼저 세운다. 정적 소멸은 선 순서의 반대라, 거절 목록이 첫 거절이나 `collectProblems` 때 늦게 서면 그보다 먼저 선 등록자보다
                 *          먼저 죽고, 그 등록자의 `unregisterType` 이 죽은 목록을 훑는다(ASan heap-use-after-free, 단위 테스트 프로세스 끝).
                 */
                static LockedRegistrationList<const AssetTypeDef>& getTypes()
            {
                (void)getRejected();
                return getTypeStorage();
            }

            /** @brief @p def 의 접미사 중 점으로 시작하지 않거나 그대로 읽는데 JSON 인 것입니다. 없으면 nullptr 입니다. */
            static const AssetSuffix* findDisallowedSuffix( const AssetTypeDef& def )
            {
                for ( uint32 index = 0; index < def._suffixCount; ++index )
                {
                    if ( startsWithDot( def._pSuffix[index] ) == false || AssetTypeRegistry::isSuffixFormatAllowed( def._pSuffix[index] ) == false )
                        return &def._pSuffix[index];
                }
                return nullptr;
            }

            /** @brief @p suffix 가 점으로 시작하면 true 입니다. `AssetCookPath::toSourcePath` 가 원본 접미사의 마지막 확장자를 점으로 찾는다. */
            static bool startsWithDot( const AssetSuffix& suffix ) { return suffix._text.empty() == false && suffix._text.front() == '.'; }

            /** @brief @p def 의 접미사를 이름이 다른 올린 종류가 이미 쥐었으면 그 종류입니다(@p types 는 잠금 안의 목록). 같은 이름은 리로드 대체 · 이름 중복이라 여기서 보지 않는다. */
            static const AssetTypeDef* findSuffixOwner( const TypeList& types, const AssetTypeDef& def )
            {
                for ( const AssetTypeDef* pType : types.getItems() )
                {
                    if ( pType == &def || StringUtil::equals( pType->_name, def._name, TextCase::IgnoreCase ) )
                        continue;
                    for ( uint32 own = 0; own < pType->_suffixCount; ++own )
                    {
                        for ( uint32 index = 0; index < def._suffixCount; ++index )
                        {
                            if ( StringUtil::equals( pType->_pSuffix[own]._text, def._pSuffix[index]._text, TextCase::IgnoreCase ) )
                                return pType;
                        }
                    }
                }
                return nullptr;
            }

            /** @brief @p def 를 @p types 에 올립니다(잠금 안). 막히면(접미사 꼴 · 접미사 주인 · 같은 이름 · 빈 이름) 올리지 않고 false 입니다 — 거절 목록에 넣는 것은 부르는 쪽이다. */
            [[nodiscard]] static bool tryAdd( TypeList& types, const AssetTypeDef& def )
            {
                if ( findDisallowedSuffix( def ) != nullptr || findSuffixOwner( types, def ) != nullptr )
                    return false;
                const RegistrationResult result = types.add( &def, def._name );
                return result != RegistrationResult::DuplicateName && result != RegistrationResult::EmptyName;
            }

            /** @brief 문제 한 줄입니다. */
            static string makeProblem( string_view what, string_view first, string_view second )
            {
                StringBuilder<constant::buffer::kMax256> sb;
                sb.appendFormat( "%#: '%#' and '%#'", what, first, second );
                return string( sb.c_str(), sb.size() );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool AssetPathRule::matches( string_view assetID ) const
    {
        if ( isEmpty() )
            return false;
        if ( _prefix.empty() == false && StringUtil::startsWith( assetID, _prefix, TextCase::IgnoreCase ) == false )
            return false;
        if ( _contains.empty() == false && StringUtil::contains( assetID, _contains, TextCase::IgnoreCase ) == false )
            return false;
        return _suffix.empty() || StringUtil::endsWith( assetID, _suffix, TextCase::IgnoreCase );
    }

    void AssetTypeRegistry::registerType( const AssetTypeDef& def )
    {
        using Internal = AssetTypeRegistryInternal;
        Internal::getTypes().withLock( [&def]( Internal::TypeList& types )
        {
            if ( Internal::tryAdd( types, def ) == false )
                (void)Internal::getRejected().add( &def ); // 까닭은 `collectProblems` 가 지금 목록과 견줘 낸다 — 막은 쪽이 내려가면 `unregisterType` 이 다시 올린다
        } );
    }

    bool AssetTypeRegistry::isSuffixFormatAllowed( const AssetSuffix& suffix )
    {
        return suffix._role == AssetSuffixRole::CookSource || StringUtil::endsWith( suffix._text, ".json", TextCase::IgnoreCase ) == false;
    }

    void AssetTypeRegistry::unregisterType( const AssetTypeDef& def )
    {
        using Internal = AssetTypeRegistryInternal;
        Internal::getTypes().withLock( [&def]( Internal::TypeList& types )
        {
            if ( types.remove( &def ) == false ) // 빼면 대체당했던 옛 등록이 돌아올 수 있다 — 접미사 찾기는 목록을 그대로 훑는다
            {
                (void)Internal::getRejected().remove( &def );
                return;
            }
            // 이 종류가 막았던 등록(같은 접미사 · 같은 이름)을 다시 올린다. 두면 그 종류가 표 밖에서 조용히 없고, 문제 보고는 막은 쪽을 찾지 못해 까닭을 틀리게 적는다.
            vector<const AssetTypeDef*> listRetry;
            for ( const AssetTypeDef* pRejected : Internal::getRejected().getItems() )
            {
                listRetry.push_back( pRejected );
            }
            for ( const AssetTypeDef* pRejected : listRetry )
            {
                if ( Internal::tryAdd( types, *pRejected ) )
                    (void)Internal::getRejected().remove( pRejected );
            }
        } );
    }

    const AssetTypeDef* AssetTypeRegistry::findType( string_view name )
    {
        return AssetTypeRegistryInternal::getTypes().findByName( name );
    }

    void AssetTypeRegistry::collectPathMatches( string_view assetID, vector<const AssetTypeDef*>& outListType )
    {
        outListType.clear();
        vector<const AssetTypeDef*> listDeclared;
        AssetTypeRegistryInternal::getTypes().withLock( [&]( const AssetTypeRegistryInternal::TypeList& types )
        {
            for ( const AssetTypeDef* pType : types.getItems() )
            {
                if ( pType->_bPackDeclared )
                    listDeclared.push_back( pType );
                else if ( pType->_pathRule.matches( assetID ) )
                    outListType.push_back( pType );
            }
        } );
        if ( listDeclared.empty() )
            return;
        // 팩이 선언하는 종류는 매니페스트가 답한다(잠금 밖 — 칸이 매니페스트를 읽는다). 칸이 없으면 `getSubsystem` 이 멈춘다.
        AssetKindDeclaration declaration;
        if ( engine::getSubsystem<IAssetKindSource>().tryFindDeclaration( assetID, declaration ) == false )
            return;
        for ( const AssetTypeDef* pType : listDeclared )
        {
            if ( StringUtil::equals( pType->_name, declaration._kind, TextCase::IgnoreCase ) )
                outListType.push_back( pType );
        }
    }

    bool AssetTypeRegistry::isDeclaredAs( string_view assetID, const AssetTypeDef& def )
    {
        AssetKindDeclaration declaration;
        return def._bPackDeclared && engine::getSubsystem<IAssetKindSource>().tryFindDeclaration( assetID, declaration ) &&
               StringUtil::equals( def._name, declaration._kind, TextCase::IgnoreCase );
    }

    bool AssetTypeRegistry::validateLoad( const AssetTypeDef& def, const AssetID& assetID )
    {
        if ( def._loader._pValidateLoad == nullptr )
            return false;
        const ScopedMemoryTag memoryScope{ def._loader._memoryTag };
        return def._loader._pValidateLoad( assetID ); // 잠금 밖이다 — 로더가 다른 종류를 찾는다
    }

    vector<const AssetTypeDef*> AssetTypeRegistry::collectTypes()
    {
        return AssetTypeRegistryInternal::getTypes().withLock( []( const AssetTypeRegistryInternal::TypeList& types ) -> vector<const AssetTypeDef*>
        { return types.getItems(); } );
    }

    const AssetSuffix* AssetTypeDef::findSuffix( string_view path ) const
    {
        const AssetSuffix* pBest = nullptr;
        for ( uint32 index = 0; index < _suffixCount; ++index )
        {
            const AssetSuffix& suffix  = _pSuffix[index];
            const bool         bLonger = pBest == nullptr || pBest->_text.size() < suffix._text.size(); // 가장 긴 것(`.prefab.json` 이 `.prefab` 보다 먼저)
            if ( bLonger && StringUtil::endsWith( path, suffix._text, TextCase::IgnoreCase ) )
                pBest = &suffix;
        }
        return pBest;
    }

    AssetSuffixMatch AssetTypeRegistry::findSuffix( string_view path )
    {
        return AssetTypeRegistryInternal::getTypes().withLock( [path]( const AssetTypeRegistryInternal::TypeList& types )
        {
            AssetSuffixMatch best{};
            for ( const AssetTypeDef* pType : types.getItems() )
            {
                for ( uint32 index = 0; index < pType->_suffixCount; ++index )
                {
                    const AssetSuffix& suffix  = pType->_pSuffix[index];
                    const bool         bLonger = best.isMatched() == false || best._pSuffix->_text.size() < suffix._text.size(); // 가장 긴 것, 같으면 먼저 올린 것
                    if ( bLonger && StringUtil::endsWith( path, suffix._text, TextCase::IgnoreCase ) )
                        best = AssetSuffixMatch{ pType, &suffix };
                }
            }
            return best;
        } );
    }

    bool AssetTypeRegistry::isPathOfType( string_view path, const AssetTypeDef& def )
    {
        const AssetSuffixMatch match = findSuffix( path );
        return match.isMatched() && match._pType->_name == def._name;
    }

    string_view AssetTypeRegistry::findExcludeGroup( string_view path )
    {
        const AssetSuffixMatch match = findSuffix( path );
        return match.isMatched() ? match._pType->_excludeGroup : string_view{};
    }

    bool AssetTypeRegistry::hasExcludeGroup( string_view group )
    {
        if ( group.empty() )
            return false;
        bool bFound = false;
        AssetTypeRegistryInternal::getTypes().withLock( [&]( const AssetTypeRegistryInternal::TypeList& types )
        {
            for ( const AssetTypeDef* pType : types.getItems() )
            {
                if ( StringUtil::equals( pType->_excludeGroup, group, TextCase::IgnoreCase ) )
                {
                    bFound = true;
                    return;
                }
            }
        } );
        return bFound;
    }

    void AssetTypeRegistry::collectProblems( vector<string>& outListProblem )
    {
        using Internal = AssetTypeRegistryInternal;
        Internal::getTypes().withLock( [&outListProblem]( const Internal::TypeList& types )
        {
            for ( const AssetTypeDef* pDef : Internal::getRejected().getItems() )
            {
                const AssetSuffix* const  pDisallowed = Internal::findDisallowedSuffix( *pDef );
                const AssetTypeDef* const pOwner      = pDisallowed == nullptr ? Internal::findSuffixOwner( types, *pDef ) : nullptr;
                const AssetTypeDef* const pSameName   = types.findByName( pDef->_name );
                if ( pDisallowed != nullptr && Internal::startsWithDot( *pDisallowed ) == false )
                    outListProblem.push_back( Internal::makeProblem( "asset suffix must start with '.'", pDef->_name, pDisallowed->_text ) );
                else if ( pDisallowed != nullptr )
                    outListProblem.push_back( Internal::makeProblem( "asset suffix read as-is must be XML or binary, not JSON", pDef->_name, pDisallowed->_text ) );
                else if ( pOwner != nullptr )
                    outListProblem.push_back( Internal::makeProblem( "asset suffix claimed by two types", pOwner->_name, pDef->_name ) );
                else if ( pSameName != nullptr )
                    outListProblem.push_back( Internal::makeProblem( "asset type name registered twice", pSameName->_name, pDef->_name ) );
                else
                    outListProblem.push_back( Internal::makeProblem( "asset type has no name", pDef->_name, pDef->_name ) );
            }
        } );
    }

    AssetTypeRegistrar::AssetTypeRegistrar( const AssetTypeDef& def )
        : _def{ def }
    {
        AssetTypeRegistry::registerType( _def ); // 인자는 등록 줄의 임시값일 수 있다 — 레지스트리는 주소를 들므로 자기 사본을 올린다
    }

    AssetTypeRegistrar::~AssetTypeRegistrar()
    {
        AssetTypeRegistry::unregisterType( _def );
    }
} // namespace sw
