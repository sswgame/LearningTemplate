#include "pch.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "Core/Concurrency/mutex.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/IAssetTypeSource.h"

namespace sw
{
    namespace
    {
        struct AssetTypeRegistryInternal
        {
            using TypeList = RegistrationList<const AssetTypeDesc>;

            /**
             * @class TypeTable
             * @brief 올린 종류 목록(이름 · 대소문자 무시)과, 그 목록이 받지 못한 등록의 거절 목록을 한 잠금 · 한 객체에 든 정적 등록 표입니다.
             * @details 접미사 찾기는 본 목록을 그대로 훑는다(종류는 백 개 안팎이라 따로 색인을 두지 않는다). 거절 목록(겹친 이름 · 접미사, 점 없는 접미사, JSON 으로 그대로 읽는
             *          접미사)은 까닭 문장을 들지 않고 `collectProblems` 가 본 목록과 견줘 다시 낸다. 내리기가 거절 목록의 항목을 본 목록에 다시 올리므로 두 목록의 수명이 엮인다 —
             *          따로 함수 정적으로 두면 먼저 선 쪽이 늦게 죽어 프로세스 끝에 죽은 거절 목록을 훑는다(ASan heap-use-after-free). 두 목록은 `withLock` 안에서만 만진다.
             */
            class TypeTable final
            {
            public:
                /**
                 * @brief 종류를 올리고(막히면 거절 목록에) 그 등록을 소유하는 구독을 돌려줍니다.
                 * @details 거절 목록에 든 항목도 구독을 받는다. 막은 쪽이 내려가면 다시 올라가므로, 풀릴 때 두 목록 어디서든 빼야 한다.
                 *          null 이거나 이미 두 목록 가운데 하나에 있으면 빈 구독이다. 먼저 받은 구독이 쥐어, 둘째가 놓아도 그 등록이 남는다.
                 */
                [[nodiscard]] Subscription subscribe( const AssetTypeDesc* pDef )
                {
                    {
                        scoped_lock<mutex> lock{ _mutex };
                        const bool         bAlreadyHeld = pDef == nullptr || _types.contains( pDef ) || _rejected.contains( pDef );
                        if ( bAlreadyHeld )
                            return {};
                        if ( tryAdd( _types, *pDef ) == false )
                            (void)_rejected.add( pDef ); // 까닭은 `collectProblems` 가 지금 목록과 견줘 낸다 — 막은 쪽이 내려가면 `releaseType` 이 다시 올린다
                    }
                    return _subscriptionTarget.makeSubscription( pDef ); // 잠금 밖이다 — 해제 함수가 잠금을 잡는다
                }

                /** @brief 잠금을 잡고 @p function( const 본 목록, const 거절 목록 ) 을 부릅니다. 그 반환값을 돌려줍니다. */
                template <typename TFunction>
                decltype( auto ) withLock( TFunction&& function ) const
                {
                    scoped_lock<mutex> lock{ _mutex };
                    return function( _types, _rejected );
                }

            private:
                /**
                 * @brief 등록자의 구독이 풀렸습니다. 종류를 내리고(모듈 해제), 이 종류가 막았던 등록(같은 접미사 · 같은 이름)을 다시 올린다.
                 * @details 다시 올리지 않으면 그 종류가 표 밖에서 조용히 없고, 문제 보고는 막은 쪽을 찾지 못해 까닭을 틀리게 적는다.
                 */
                void releaseType( const AssetTypeDesc* pDef )
                {
                    scoped_lock<mutex> lock{ _mutex };
                    if ( _types.remove( pDef ) == false )
                    {
                        (void)_rejected.remove( pDef );
                        return;
                    }
                    const vector<const AssetTypeDesc*> listRetry = _rejected.getItems(); // 올리면서 거절 목록에서 빼므로 사본을 훑는다
                    for ( const AssetTypeDesc* pRejected : listRetry )
                    {
                        if ( tryAdd( _types, *pRejected ) )
                            (void)_rejected.remove( pRejected );
                    }
                }

            private:
                mutable mutex _mutex;
                TypeList      _types{ "AssetTypeRegistry", RegistrationOrder::Insertion, TextCase::IgnoreCase };
                TypeList      _rejected{ "AssetTypeRejected" };
                /** @brief `subscribe` 가 낸 구독입니다. 맨 끝 멤버라 먼저 닫혀, 진행 중인 해제가 잠금 · 목록이 사라지기 전에 끝난다. */
                Subscription::Target<const AssetTypeDesc> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<const AssetTypeDesc>::ReleaseFunction, &TypeTable::releaseType, this ) };
            };

            /** @brief 표 하나입니다. 함수 정적이라 다른 TU · DLL 의 정적 등록자가 먼저 와도 서 있고 등록자보다 늦게 사라진다. */
            static TypeTable& getTypes()
            {
                static TypeTable s_types;
                return s_types;
            }

            /** @brief @p def 의 접미사 중 점으로 시작하지 않거나 그대로 읽는데 JSON 인 것입니다. 없으면 nullptr 입니다. */
            static const AssetSuffix* findDisallowedSuffix( const AssetTypeDesc& def )
            {
                for ( uint32 index = 0; index < def._suffixCount; ++index )
                {
                    if ( startsWithDot( def._pSuffix[index] ) == false || AssetTypeRegistryInternal::isSuffixFormatAllowed( def._pSuffix[index] ) == false )
                        return &def._pSuffix[index];
                }
                return nullptr;
            }

            /** @brief @p def 의 접미사 중 @p accept 가 받고 @p path 끝에 맞는 가장 긴 것(`.prefab.bin` 이 `.prefab` 보다 먼저, 같으면 먼저 적은 것)입니다. 없으면 nullptr 입니다. */
            template <typename FAccept>
            static const AssetSuffix* findLongestSuffix( const AssetTypeDesc& def, string_view path, const FAccept& accept )
            {
                const AssetSuffix* pBest = nullptr;
                for ( uint32 index = 0; index < def._suffixCount; ++index )
                {
                    const AssetSuffix& suffix     = def._pSuffix[index];
                    const bool         bCandidate = ( pBest == nullptr || pBest->_text.size() < suffix._text.size() ) && accept( suffix );
                    if ( bCandidate && StringUtil::endsWith( path, suffix._text, TextCase::IgnoreCase ) )
                        pBest = &suffix;
                }
                return pBest;
            }

            /** @brief @p suffix 가 점으로 시작하면 true 입니다. `AssetCookPath::toSourcePath` 가 원본 접미사의 마지막 확장자를 점으로 찾는다. */
            static bool startsWithDot( const AssetSuffix& suffix ) { return suffix._text.empty() == false && suffix._text.front() == '.'; }

            /** @brief @p def 의 접미사를 이름이 다른 올린 종류가 이미 쥐었으면 그 종류입니다(@p types 는 잠금 안의 목록). 같은 이름은 이름 중복이라 여기서 보지 않는다. */
            static const AssetTypeDesc* findSuffixOwner( const TypeList& types, const AssetTypeDesc& def )
            {
                for ( const AssetTypeDesc* pType : types.getItems() )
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
            [[nodiscard]] static bool tryAdd( TypeList& types, const AssetTypeDesc& def )
            {
                if ( findDisallowedSuffix( def ) != nullptr || findSuffixOwner( types, def ) != nullptr )
                    return false;
                const RegistrationResult result = types.add( &def, def._name );
                return result != RegistrationResult::DuplicateName && result != RegistrationResult::EmptyName;
            }

            /**
             * @brief 경로 규칙이 @p assetID 에 맞는 종류, 이어서 팩 매니페스트가 선언한 종류마다 @p visit 를 부릅니다(`collectPathMatches` · `findSingleMatch` 의 몸통).
             * @details 팩이 선언하는 종류는 매니페스트가 답한다(잠금 밖 — 칸이 매니페스트를 읽는다). 칸이 없으면 `getSubsystem` 이 멈춘다.
             *          잠금을 두 번 잡는 대신 중간 목록을 만들지 않는다 — 카탈로그 목록 · 맵 검사가 에셋마다 부른다.
             */
            template <typename FVisit>
            static void forEachPathMatch( string_view assetID, const FVisit& visit )
            {
                bool bAnyDeclared = false;
                getTypes().withLock( [&]( const TypeList& types, const TypeList& )
                {
                    for ( const AssetTypeDesc* pType : types.getItems() )
                    {
                        if ( pType->_bPackDeclared )
                            bAnyDeclared = true;
                        else if ( pType->_pathRule.matches( assetID ) )
                            visit( pType );
                    }
                } );
                if ( bAnyDeclared == false )
                    return;
                IAssetTypeSource::Declaration declaration;
                if ( engine::EngineScopeUtil::getSubsystem<IAssetTypeSource>().tryGetDeclaration( assetID, declaration ) == false )
                    return;
                getTypes().withLock( [&]( const TypeList& types, const TypeList& )
                {
                    for ( const AssetTypeDesc* pType : types.getItems() )
                    {
                        if ( pType->_bPackDeclared && StringUtil::equals( pType->_name, declaration._type, TextCase::IgnoreCase ) )
                            visit( pType );
                    }
                } );
            }

            /** @brief 문제 한 줄입니다. */
            static string makeProblem( string_view what, string_view first, string_view second )
            {
                StringBuilder<constant::buffer::kMax256> sb;
                sb.appendFormat( "%#: '%#' and '%#'", what, first, second );
                return string( sb.c_str(), sb.size() );
            }

            /** @brief 에셋 접미사의 형식이 허용되는지입니다. `.json` 으로 끝나는 접미사는 쿠킹 입력(`CookSource`)일 때만 true 입니다. */
            static bool isSuffixFormatAllowed( const AssetSuffix& suffix )
            {
                return suffix._role == AssetSuffixRole::CookSource || StringUtil::endsWith( suffix._text, ".json", TextCase::IgnoreCase ) == false;
            }
        };
    } // namespace

    bool AssetTypeDesc::PathRule::matches( string_view assetID ) const
    {
        if ( isEmpty() )
            return false;
        if ( _prefix.empty() == false && StringUtil::startsWith( assetID, _prefix, TextCase::IgnoreCase ) == false )
            return false;
        if ( _contains.empty() == false && StringUtil::contains( assetID, _contains, TextCase::IgnoreCase ) == false )
            return false;
        return _suffix.empty() || StringUtil::endsWith( assetID, _suffix, TextCase::IgnoreCase );
    }

    const AssetTypeDesc* AssetTypeRegistry::findType( string_view name )
    {
        return AssetTypeRegistryInternal::getTypes().withLock( [name]( const AssetTypeRegistryInternal::TypeList& types, const AssetTypeRegistryInternal::TypeList& )
        { return types.findByName( name ); } );
    }

    void AssetTypeRegistry::collectPathMatches( string_view assetID, vector<const AssetTypeDesc*>& outListType )
    {
        outListType.clear();
        AssetTypeRegistryInternal::forEachPathMatch( assetID, [&]( const AssetTypeDesc* pType )
        { outListType.push_back( pType ); } );
    }

    const AssetTypeDesc* AssetTypeRegistry::findSingleMatch( string_view assetID )
    {
        const AssetTypeDesc* pFirst = nullptr;
        uint32               count  = 0;
        AssetTypeRegistryInternal::forEachPathMatch( assetID, [&]( const AssetTypeDesc* pType )
        {
            if ( count == 0 )
                pFirst = pType;
            ++count;
        } );
        return count == 1 ? pFirst : nullptr;
    }

    bool AssetTypeRegistry::isDeclaredAs( string_view assetID, const AssetTypeDesc& def )
    {
        IAssetTypeSource::Declaration declaration;
        return def._bPackDeclared && engine::EngineScopeUtil::getSubsystem<IAssetTypeSource>().tryGetDeclaration( assetID, declaration ) &&
               StringUtil::equals( def._name, declaration._type, TextCase::IgnoreCase );
    }

    bool AssetTypeRegistry::validateLoad( const AssetTypeDesc& def, const AssetID& assetID )
    {
        if ( def._loader._pValidateLoad == nullptr )
            return false;
        const ScopedMemoryTag memoryScope{ def._loader._memoryTag };
        return def._loader._pValidateLoad( assetID ); // 잠금 밖이다 — 로더가 다른 종류를 찾는다
    }

    vector<const AssetTypeDesc*> AssetTypeRegistry::collectTypes()
    {
        return AssetTypeRegistryInternal::getTypes().withLock( []( const AssetTypeRegistryInternal::TypeList& types, const AssetTypeRegistryInternal::TypeList& ) -> vector<const AssetTypeDesc*>
        { return types.getItems(); } );
    }

    const AssetSuffix* AssetTypeDesc::findSuffix( string_view path ) const
    {
        return AssetTypeRegistryInternal::findLongestSuffix( *this, path, []( const AssetSuffix& )
        { return true; } );
    }

    const AssetSuffix* AssetTypeDesc::findSuffix( string_view path, std::initializer_list<AssetSuffixRole> listRole ) const
    {
        return AssetTypeRegistryInternal::findLongestSuffix( *this, path, [listRole]( const AssetSuffix& suffix )
        { return VectorUtil::contains( listRole, suffix._role ); } );
    }

    string_view AssetTypeDesc::findStem( string_view path, std::initializer_list<AssetSuffixRole> listRole ) const
    {
        const AssetSuffix* pSuffix = findSuffix( path, listRole );
        return pSuffix == nullptr ? string_view{} : path.substr( 0, path.size() - pSuffix->_text.size() );
    }

    string AssetTypeDesc::makeCompanionPath( string_view path, std::initializer_list<AssetSuffixRole> listRole, string_view companionSuffix ) const
    {
        const string_view stem = findStem( path, listRole );
        if ( stem.empty() )
            return {};
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", stem, companionSuffix );
        return builder.toString();
    }

    AssetTypeRegistry::SuffixMatch AssetTypeRegistry::findSuffix( string_view path )
    {
        return AssetTypeRegistryInternal::getTypes().withLock( [path]( const AssetTypeRegistryInternal::TypeList& types, const AssetTypeRegistryInternal::TypeList& )
        {
            SuffixMatch best{};
            for ( const AssetTypeDesc* pType : types.getItems() )
            {
                const AssetSuffix* const pSuffix = pType->findSuffix( path );
                const bool               bLonger = pSuffix != nullptr && ( best.isMatched() == false || best._pSuffix->_text.size() < pSuffix->_text.size() ); // 같으면 먼저 올린 것
                if ( bLonger )
                    best = SuffixMatch{ pType, pSuffix };
            }
            return best;
        } );
    }

    bool AssetTypeRegistry::isPathOfType( string_view path, const AssetTypeDesc& def )
    {
        const SuffixMatch match = findSuffix( path );
        return match.isMatched() && match._pType->_name == def._name;
    }

    string_view AssetTypeRegistry::findExcludeGroup( string_view path )
    {
        const SuffixMatch match = findSuffix( path );
        return match.isMatched() ? match._pType->_excludeGroup : string_view{};
    }

    void AssetTypeRegistry::collectProblems( vector<string>& outListProblem )
    {
        using Internal = AssetTypeRegistryInternal;
        Internal::getTypes().withLock( [&outListProblem]( const Internal::TypeList& types, const Internal::TypeList& rejected )
        {
            for ( const AssetTypeDesc* pDef : rejected.getItems() )
            {
                const AssetSuffix* const   pDisallowed = Internal::findDisallowedSuffix( *pDef );
                const AssetTypeDesc* const pOwner      = pDisallowed == nullptr ? Internal::findSuffixOwner( types, *pDef ) : nullptr;
                const AssetTypeDesc* const pSameName   = types.findByName( pDef->_name );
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

    AssetTypeAutoRegister::AssetTypeAutoRegister( const AssetTypeDesc& def, source_location site ) noexcept
        : _def{ def } // 인자는 등록 줄의 임시값일 수 있다. 레지스트리는 주소를 들므로 자기 사본을 올린다
        , _autoRegister{ &_def, &AssetTypeAutoRegister::subscribeType, site }
    {
    }

    Subscription AssetTypeAutoRegister::subscribeType( const AssetTypeDesc* pDef )
    {
        return AssetTypeRegistryInternal::getTypes().subscribe( pDef );
    }
} // namespace sw
