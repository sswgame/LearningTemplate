#include "pch.h"

#include "Engine/Data/Content/AssetPaths.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Diagnostics/CacheStats.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"

#include "sw/config/BuildTarget.gen.h"
#include "sw/config/ContentRoots.gen.h"
#include "sw/config/CookContract.gen.h"

#include "Foundation/AsyncFile/IContentFileSource.h"

namespace sw
{
    namespace
    {
        /** @brief 콘텐츠 배치 표(생성 헤더 `ContentRoots.gen.h` — `ContentFolders.json`)와, 에셋 id ↔ 콘텐츠 뿌리 기준 경로를 바꾸는 규칙입니다. 파이썬 짝은 `Scripts/common/content_layout.py` 의 `ContentLayout` 이다. */
        struct AssetPathsInternal
        {
            struct TypeRow
            {
                ContentRootType _type;
                string_view     _folder; ///< 도메인 폴더 아래 폴더 한 마디
                string_view     _prefix; ///< id 앞에 붙는 마디(사람이 적는 종류는 빈 글)
            };

            struct DomainRow
            {
                string_view _name;   ///< id 의 도메인 마디
                string_view _folder; ///< 콘텐츠 뿌리 아래 폴더(`engine` · `game/hub`)
            };

            struct RoleRow
            {
                AssetDomainRole _role;
                string_view     _name; ///< 도메인 이름(소문자, 마디는 `/`)
            };

            /** @brief 에셋 id 하나를 가른 것입니다. 글은 모두 받은 id 의 조각이다. */
            struct IDParts
            {
                ContentRootType  _type{ ContentRootType::Authored };
                bool             _bDevelopment{ SW_FALSE }; ///< `dev/…` 이거나 그 원본(`raw/dev/…`)인지
                const DomainRow* _pDomainRow{ nullptr };    ///< 표의 도메인. DLC 면 nullptr
                string_view      _dlcName{};                ///< DLC 이름. 표의 도메인이면 빈 글
                string_view      _domain{};                 ///< 앞 마디까지 붙은 도메인(`dev/engine`)
                string_view      _relative{};               ///< 도메인 아래(도메인 자신이면 빈 글)
            };

#define SW_CONTENT_TYPE_ROW( type, folder, prefix ) TypeRow{ ContentRootType::type, folder, prefix },
            static constexpr TypeRow kArrTypeRow[] = { SW_CONTENT_TYPE_TABLE( SW_CONTENT_TYPE_ROW ) };
#undef SW_CONTENT_TYPE_ROW

#define SW_CONTENT_DOMAIN_ROW( name, folder ) DomainRow{ name, folder },
            static constexpr DomainRow kArrDomainRow[] = { SW_CONTENT_DOMAIN_TABLE( SW_CONTENT_DOMAIN_ROW ) };
#undef SW_CONTENT_DOMAIN_ROW

#define SW_ASSET_DOMAIN_ROLE_ROW( role, name ) RoleRow{ AssetDomainRole::role, name },
            static constexpr RoleRow kArrRoleRow[] = { SW_ASSET_DOMAIN_ROLE_TABLE( SW_ASSET_DOMAIN_ROLE_ROW ) };
#undef SW_ASSET_DOMAIN_ROLE_ROW

            static constexpr const TypeRow& getTypeRow( ContentRootType type )
            { return kArrTypeRow[static_cast<size_t>( type )]; }

            static constexpr bool isOrderedByType()
            { return SW_COUNT_OF( kArrTypeRow ) == kEnumCount<ContentRootType> && EnumRange<ContentRootType>::isEnumKeyedTableOrdered( kArrTypeRow, &TypeRow::_type ); }
            static constexpr bool isOrderedByRole()
            { return SW_COUNT_OF( kArrRoleRow ) == kEnumCount<AssetDomainRole> && EnumRange<AssetDomainRole>::isEnumKeyedTableOrdered( kArrRoleRow, &RoleRow::_role ); }

            /** @brief @p rest 의 첫 마디를 떼어 돌려줍니다. 마지막 마디였으면 @p rest 는 빈 글이 됩니다. */
            static string_view popComponent( string_view& rest )
            {
                const size_t      separator = rest.find_first_of( PathRules::kSeparators );
                const string_view head      = rest.substr( 0, separator );
                rest                        = separator == string_view::npos ? string_view{} : rest.substr( separator + 1 );
                return head;
            }

            /** @brief @p rest 가 폴더 @p folder(마디 여럿일 수 있다) 자신이거나 그 아래면 그만큼 떼고 true 입니다. 대소문자는 디스크 규칙입니다. */
            [[nodiscard]] static bool tryStripFolder( string_view& rest, string_view folder )
            {
                const bool bAtBoundary = rest.size() == folder.size() || ( rest.size() > folder.size() && CharUtil::isPathSeparator( rest[folder.size()] ) );
                if ( bAtBoundary == false || PathRules::isSameFoldedDiskText( rest.substr( 0, folder.size() ), folder ) == false )
                    return false;
                rest = rest.size() == folder.size() ? string_view{} : rest.substr( folder.size() + 1 );
                return true;
            }

            /** @brief id 의 마디 @p component 가 표의 마디 @p name(빈 글이면 맞지 않는다)인지입니다. */
            static bool isMark( string_view component, string_view name )
            { return name.empty() == false && StringUtil::equals( component, name, TextCase::IgnoreCase ); }

            static const DomainRow* findDomainRow( string_view name )
            {
                for ( const DomainRow& row : kArrDomainRow )
                {
                    if ( isMark( name, row._name ) )
                        return &row;
                }
                return nullptr;
            }

            /** @brief @p domain 앞의 개발 전용 마디(`dev/`)를 뗀 이름입니다. 없으면 그대로입니다. */
            static string_view stripDevelopmentPrefix( string_view domain )
            {
                const string_view under = AssetPaths::findUnderDomain( domain, getTypeRow( ContentRootType::Development )._prefix );
                return under.empty() ? domain : under;
            }

            /** @brief @p assetID 를 가릅니다. 콘텐츠 도메인이 아니면(도메인 없는 키 · 역할 도메인 · `dev` 뿐인 글) 없음입니다. */
            [[nodiscard]] static optional<IDParts> splitAssetID( string_view assetID )
            {
                IDParts     parts;
                string_view rest = assetID;
                string_view last = popComponent( rest );
                if ( isMark( last, getTypeRow( ContentRootType::Source )._prefix ) )
                {
                    parts._type = ContentRootType::Source;
                    last        = popComponent( rest );
                }
                if ( isMark( last, getTypeRow( ContentRootType::Development )._prefix ) )
                {
                    parts._type         = parts._type == ContentRootType::Source ? ContentRootType::Source : ContentRootType::Development;
                    parts._bDevelopment = SW_TRUE;
                    last                = popComponent( rest );
                }
                if ( isMark( last, SW_CONTENT_DLC_DOMAIN ) )
                {
                    last           = popComponent( rest );
                    parts._dlcName = last;
                }
                else
                {
                    parts._pDomainRow = findDomainRow( last );
                }
                if ( parts._pDomainRow == nullptr && parts._dlcName.empty() )
                    return nullopt;
                parts._domain   = assetID.substr( 0, static_cast<size_t>( last.data() + last.size() - assetID.data() ) );
                parts._relative = rest;
                return parts;
            }

            /** @brief 가른 id 의 종류 폴더입니다(콘텐츠 뿌리 기준 — `engine/resource` · `game/hub/dlc/<이름>/raw/dev`). @p platformID 를 주면 그 플랫폼 전용 폴더입니다(`engine/platform/android/resource`). */
            static string makeTypeFolder( const IDParts& parts, string_view platformID = {} )
            {
                string domainFolder = parts._pDomainRow != nullptr ? string( parts._pDomainRow->_folder ) : PathUtil::joinPath( SW_CONTENT_DLC_FOLDER, StringUtil::toLower( parts._dlcName ) );
                if ( platformID.empty() == false )
                    domainFolder = PathUtil::joinPath( PathUtil::joinPath( domainFolder, SW_CONTENT_PLATFORM_FOLDER ), platformID );
                const string typeFolder   = PathUtil::joinPath( domainFolder, getTypeRow( parts._type )._folder );
                const bool   bSourceOfDev = parts._type == ContentRootType::Source && parts._bDevelopment;
                return bSourceOfDev ? PathUtil::joinPath( typeFolder, getTypeRow( ContentRootType::Development )._prefix ) : typeFolder;
            }

            /**
             * @brief 에셋 id @p assetID 를 덮는 플랫폼 @p platformID(소문자)의 전용 파일입니다. 전용 파일과 기본 파일이 모두 있어야 하고, 아니면 빈 경로입니다.
             * @details 기본 파일이 없는 전용 파일은 쿠킹 오류(`collectPlatformFiles`)라 개발 실행도 못 찾은 것으로 본다. 임포트 원본은 대상이 아니다.
             */
            static AbsolutePath findPlatformFile( const AbsolutePath& contentRoot, string_view platformID, string_view assetID )
            {
                const optional<IDParts> parts        = splitAssetID( assetID );
                const bool              bHasPlatform = contentRoot.empty() == false && platformID.empty() == false && parts.has_value() && parts->_type != ContentRootType::Source;
                if ( bHasPlatform == false )
                    return {};
                AbsolutePath platformPath = contentRoot.join( makeTypeFolder( *parts, platformID ) ).join( parts->_relative );
                if ( FileUtil::isRegularFile( platformPath ) == false || FileUtil::isRegularFile( AssetPaths::joinContentPath( contentRoot, assetID ) ) == false )
                    platformPath = AbsolutePath{};
                return platformPath;
            }

            /**
             * @brief 콘텐츠 뿌리 기준 경로 @p relative 의 에셋 id 입니다(`splitAssetID` · `makeTypeFolder` 의 짝). 종류 폴더 밖이면 빈 글입니다.
             * @param platformID 비지 않으면 그 플랫폼의 전용 파일 경로만 풉니다.
             */
            static string makeAssetID( string_view relative, string_view platformID = {} )
            {
                string_view rest = relative;
                string      domain;
                if ( tryStripFolder( rest, SW_CONTENT_DLC_FOLDER ) ) // 게임 폴더 안이라 도메인 표보다 먼저 본다
                {
                    const string_view name = popComponent( rest );
                    if ( name.empty() )
                        return {};
                    domain = PathUtil::joinPath( SW_CONTENT_DLC_DOMAIN, name );
                }
                else
                {
                    const DomainRow* const pRow = VectorUtil::findIf( kArrDomainRow, [&rest]( const DomainRow& row )
                    { return tryStripFolder( rest, row._folder ); } );
                    if ( pRow == nullptr )
                        return {};
                    domain = pRow->_name;
                }
                const bool bPlatformPath = platformID.empty() == false;
                const bool bUnderDomain  = bPlatformPath == false || ( tryStripFolder( rest, SW_CONTENT_PLATFORM_FOLDER ) && tryStripFolder( rest, platformID ) );
                if ( bUnderDomain == false )
                    return {};
                const string_view    typeFolder      = popComponent( rest );
                const TypeRow* const pType           = VectorUtil::findIf( kArrTypeRow, [typeFolder]( const TypeRow& row )
                { return PathRules::isSameFoldedDiskText( typeFolder, row._folder ); } );
                const bool           bPlatformSource = bPlatformPath && pType != nullptr && pType->_type == ContentRootType::Source; // 임포트 원본은 플랫폼마다 나누지 않는다
                if ( pType == nullptr || bPlatformSource )
                    return {};
                const string_view developmentPrefix = getTypeRow( ContentRootType::Development )._prefix;
                if ( pType->_type == ContentRootType::Source && tryStripFolder( rest, developmentPrefix ) )
                    domain = PathUtil::joinPath( developmentPrefix, domain );
                string id = pType->_prefix.empty() ? domain : PathUtil::joinPath( pType->_prefix, domain );
                if ( rest.empty() == false )
                    id = PathUtil::normalizeSeparators( PathUtil::joinPath( id, rest ) );
                return id;
            }

            /** @brief 콘텐츠 뿌리 @p contentRoot 의 디스크에 있는 DLC 이름입니다(이름 차례 — `FileUtil::collectFolders` 의 차례). */
            static vector<string> collectDLCNames( const AbsolutePath& contentRoot )
            {
                vector<string> listName;
                if ( contentRoot.empty() )
                    return listName;
                vector<AbsolutePath> listFolder;
                (void)FileUtil::collectFolders( contentRoot.join( SW_CONTENT_DLC_FOLDER ), listFolder, ScanDepth::TopOnly ); // DLC 폴더가 없으면 DLC 가 없는 게임이다
                for ( const AbsolutePath& folder : listFolder )
                {
                    listName.emplace_back( PathUtil::getFileNamePart( folder.str() ) );
                }
                return listName;
            }

            /** @brief @p root 아래 도메인의 디스크 폴더입니다. 없으면 빈 경로입니다(새 표를 짓는 동안 그 표의 루트로 푼다). */
            static AbsolutePath findDomainFolderUnder( const AbsolutePath& root, string_view domainName )
            {
                if ( root.empty() || domainName.empty() )
                    return {};
                AbsolutePath domainDir = AssetPaths::joinContentPath( root, domainName );
                if ( FileUtil::isFolder( domainDir ) == false )
                    domainDir = AbsolutePath{};
                return domainDir;
            }

            /** @brief @p root 와 우선순위 @p listPriority 로 검색 루트 목록을 짓습니다(디스크를 본다 — 잠금 밖에서 부른다). 도메인을 이름으로 풀고 `dlc` · `dev/dlc` 는 디스크의 DLC 전부로 펼친다. */
            static vector<AbsolutePath> makeAssetFolders( const AbsolutePath& root, const vector<string>& listPriority )
            {
                vector<AbsolutePath> listFolder;
                if ( root.empty() )
                    return listFolder;
                const vector<string> listDLC = collectDLCNames( root );
                listFolder.reserve( listPriority.size() + listDLC.size() );
                // 순서는 우선순위 그대로 두고 같은 폴더는 한 번만 넣는다.
                const auto addDomain = [&root, &listFolder]( string_view domain )
                {
                    const AbsolutePath domainDir = findDomainFolderUnder( root, domain );
                    if ( domainDir.empty() == false )
                        VectorUtil::addUnique( listFolder, domainDir );
                };
                for ( const string& tokenRaw : listPriority )
                {
                    const string token = PathUtil::normalizePath( tokenRaw ).str();
                    if ( isMark( stripDevelopmentPrefix( token ), SW_CONTENT_DLC_DOMAIN ) == false )
                    {
                        addDomain( token );
                        continue;
                    }
                    for ( const string& name : listDLC )
                    {
                        addDomain( PathUtil::joinPath( token, name ) );
                    }
                }
                return listFolder;
            }

            /**
             * @brief 이 플랫폼의 파일 시스템이 대소문자를 구분하는지입니다. POSIX 쪽은 구분합니다 — Windows 는 소문자로 이어도 같은 폴더라 새 경로를 디스크 표기에 맞출 일이 없습니다.
             * @details `findLooseFile` 의 `SW_PLATFORM_POSIX` 재시도와 같은 기준입니다. `toDiskPath` 는 이 값으로 분기해 Windows 에서도 같은 코드가 컴파일됩니다.
             */
#if defined( SW_PLATFORM_POSIX )
            static constexpr bool kCaseSensitiveFileSystem = true;
#elif defined( SW_PLATFORM_WINDOWS )
            static constexpr bool kCaseSensitiveFileSystem = false;
#else
    #error "Unsupported platform"
#endif

            /**
             * @brief 에셋 id 글에 `:` · NUL 이 있으면 true 입니다(`normalizeAssetID` · `findLooseFile` · `collectLooseFolders` 의 입구 검사).
             * @details `:` 는 Windows 에서 대체 데이터 스트림 · 드라이브 상대 경로로 풀리고, NUL 은 OS 호출에서 글을 자른다. id 는 모드 · 서버 글에서도 오므로 디스크에 닿기 전에 막는다.
             */
            [[nodiscard]] static bool hasForbiddenIDChar( string_view text )
            { return text.find( ':' ) != string_view::npos || text.find( '\0' ) != string_view::npos; }

            /**
             * @brief 락 없이 읽는 표(검색 목록 · 루트 · 호스트 제외 그룹)를 갈아 끼우는 API 가 병렬 단계 중에 불리지 않았는지 단언합니다.
             * @details 쓰기는 메인 스레드의 직렬 구간(기동 · 설정 로드 · 에디터 모드 전환)에서만 한다. `initialize()` 의 첫 호출은 소유자의 기동(직렬)이라 대상이 아니다.
             * @param pAPIName 로그에 남길 API 이름
             */
            static void assertSerialPhase( const utf8* pAPIName )
            {
                SW_LOG_ASSERT( TaskSubsystem::isInParallelBody() == false && TaskSubsystem::isOnPoolWorkerThread() == false,
                               "AssetPaths::%# swaps the lock-free path table and must run in a serial phase (not on a worker or inside a parallel body)", pAPIName );
            }

            /**
             * @brief 검색 · 도메인 루트 하나 아래에 파일이 있으면 절대 경로를 반환합니다.
             * @param root 절대 루트
             * @param relFile 루트 아래 상대 파일
             * @return 있으면 그 경로, 없으면 빈 경로
             */
            static AbsolutePath findUnderRoot( const AbsolutePath& root, string_view relFile )
            {
                if ( root.empty() )
                    return {};
                // 빈 키는 도메인 루트 자신이다(`game` 처럼 도메인 폴더를 가리키는 id — `mapGlobalIDToRoot` 가 빈 키로 돌려준다).
                AbsolutePath absolutePath = root.join( relFile );
                if ( FileUtil::exists( absolutePath ) == false )
                    absolutePath = AbsolutePath{};
                return absolutePath;
            }

            /**
             * @brief 검색 루트 목록을 돌며 findUnderRoot 를 부릅니다.
             * @param listRoot findLooseFile 검색 루트들
             * @param relFile 상대 파일 키
             * @return 처음 찾은 절대 경로입니다. 없으면 빈 경로입니다.
             */
            static AbsolutePath findAmongRoots( const vector<AbsolutePath>& listRoot, string_view relFile )
            {
                for ( const AbsolutePath& root : listRoot )
                {
                    AbsolutePath hit = findUnderRoot( root, relFile );
                    if ( hit.empty() == false )
                        return hit;
                }
                return {};
            }

            /**
             * @brief 원래 표기로만 찾은 @p found 가 콘텐츠 트리의 대문자 이름이면 오류를 남기고 빈 경로를 돌려줍니다(대소문자를 가리는 파일 시스템의 재시도 자리).
             * @details 콘텐츠 트리 이름은 소문자 규칙이고 만들 때 `validateLowercaseAssetName` 이 막는다. 손으로 넣은 대문자 파일을 원래 표기로 찾아 주면
             *          Windows(대소문자 무시)와 답이 갈린다 — 같은 규칙으로 거절해 로드 오류로 멈춘다(언리얼 쿠커의 대소문자 불일치 경고 자리). 붙인 디스크 도메인은 규칙 밖이다.
             */
            [[maybe_unused]] static AbsolutePath rejectUppercaseContentFile( string_view assetID, AbsolutePath found )
            {
                if ( found.empty() )
                    return found;
                const expected<void> lowercase = AssetPaths::validateLowercaseAssetName( found.str() );
                if ( lowercase.has_value() )
                    return found;
                SW_LOG_ERROR_ID( "AssetPaths.UppercaseContentFile", "'%#' resolves only to the uppercase file '%#' under Content/ - rename it to lowercase", assetID, found.str() );
                return {};
            }
        };
        static_assert( AssetPathsInternal::isOrderedByType(), "SW_CONTENT_TYPE_TABLE needs one row per ContentRootType in enum order (ContentFolders.json _typeFolders)" );
        static_assert( AssetPathsInternal::isOrderedByRole(), "SW_ASSET_DOMAIN_ROLE_TABLE needs one row per AssetDomainRole in enum order (ContentFolders.json _domainRoles)" );
        static_assert( AssetPathsInternal::kArrRoleRow[static_cast<size_t>( AssetDomainRole::ImportSource )]._name == AssetPathsInternal::getTypeRow( ContentRootType::Source )._prefix,
                       "the ImportSource role must name the source type of ContentFolders.json _typeFolders" );
        // Core 는 엔진 표를 읽기 전에 이 폴더로 빌드에 적힌 소스 트리 루트를 확인하고 콘텐츠 뿌리를 정한다(`ProcessRoots::findSourceTreeRoot` · `ProcessRoots::_content`).
        static_assert( string_view{ SW_CONTENT_FOLDER } == string_view{ constant::path::kContentFolder }, "Core's kContentFolder must match _contentFolder of ContentFolders.json" );
    } // namespace

    /**
     * @brief 객체 하나의 경로 상태 전부입니다 — 예전에는 이 파일의 프로세스 정적이었다. 묶음마다 제 잠금과 규칙을 가진 클래스 하나이고, 둘 이상을 함께 보는 해석만 여기 함수다.
     * @details 정적이던 때는 서비스가 서기 전(콘텐츠 루트 단계 · `setHostTarget` · `AssetManager::initializeSubsystem`)과 엔진 없는 도구가 같은 한 벌을 나눠 썼고,
     *          캐시만 떼어 서비스로 보내면 한 상태가 두 주인으로 갈렸다. 이제 주인은 이 객체를 가진 쪽(`ContentRootSubsystem` · 도구) 하나다.
     */
    struct AssetPaths::State
    {
        /**
         * @brief 경로 표(프로젝트 · 콘텐츠 루트, 검색 우선순위 · 검색 루트, 호스트가 읽지 않는 에셋 묶음)를 들고 갈아 끼웁니다.
         * @details 표는 만든 뒤 바꾸지 않는다. 읽는 쪽(로더 · 디코드 워커 · 게임 스레드)은 지금 표를 원자 포인터로 한 번 잡아 잠금 없이 읽는다 — 쓰는 쪽이 칸을 제자리에서 고치던 때는
         *          읽는 쪽이 반쯤 고친 벡터를 볼 수 있었다. 쓰기는 사본을 고쳐 새 표로 갈아 끼운다(`publish`).
         */
        class PathTables
        {
        public:
            /** @brief 경로 표 하나입니다. */
            struct Table
            {
                AbsolutePath          _contentRootFolderPath{};                ///< Content/ 최상위 루트(유일한 기준점)
                vector<string>        _listSearchPriority{};                   ///< 검색 우선순위 토큰 목록
                vector<AbsolutePath>  _listAssetFolder{};                      ///< findLooseFile 의 검색 루트 목록
                optional<BuildTarget> _excludingHostTarget{};                  ///< 읽지 않는 에셋 묶음이 있는 호스트 대상(`isExcludedForTarget` 로 판정한다). 빼는 묶음이 없으면 비어 판정을 건너뛴다
                AbsolutePath          _cookedOverlayFolder{};                  ///< 쿠킹 세션이 콘텐츠 루트 위에 덮는 쿠킹 폴더(`openCookSession`). 비면 덮지 않는다
                string                _targetPlatformID{ build::kPlatformID }; ///< 전용 파일로 덮을 플랫폼(소문자, `setTargetPlatform`)

                bool operator==( const Table& other ) const
                {
                    return _contentRootFolderPath == other._contentRootFolderPath && _listSearchPriority == other._listSearchPriority && _listAssetFolder == other._listAssetFolder &&
                           _excludingHostTarget == other._excludingHostTarget && _cookedOverlayFolder == other._cookedOverlayFolder && _targetPlatformID == other._targetPlatformID;
                }
            };

            /** @brief 지금 경로 표입니다. 한 번 잡아 그 안에서 읽는다(칸마다 다시 잡으면 둘 사이에 표가 바뀔 수 있다). 표는 놓지 않으므로 참조는 이 객체가 사는 동안 유효하다. */
            const Table& get() const { return *_pCurrent.load( std::memory_order_acquire ); }

            /** @brief 지금 표의 사본을 @p edit 로 고쳐 새 표로 갈아 끼웁니다. 쓰는 API(직렬 구간)만 부른다. @p edit 안에서 다시 갈아 끼우지 않는다. */
            template <typename TEdit>
            void publish( TEdit&& edit )
            {
                scoped_lock<mutex> lock( _mutex );
                unique_ptr<Table>  next = make_unique<Table>( get() );
                edit( *next );
                // 같은 내용의 표가 이미 있으면 그것으로 되돌린다 — 같은 설정을 다시 넣을 때 표가 쌓이지 않게. 지난 표를 놓지 않는 대신 늘어나는 것은
                // 서로 다른 내용뿐이다. 놓는 훅은 두지 않는다 — 읽는 쪽이 쥔 참조를 끊는 길이 된다.
                const Table* pNext = _initial == *next ? &_initial : nullptr;
                for ( size_t index = 0; pNext == nullptr && index < _listPublished.size(); ++index )
                {
                    if ( *_listPublished[index] == *next )
                        pNext = _listPublished[index].get();
                }
                if ( pNext == nullptr )
                {
                    pNext = next.get();
                    _listPublished.push_back( std::move( next ) );
                }
                _pCurrent.store( pNext, std::memory_order_release );
            }

        private:
            Table                _initial{};
            atomic<const Table*> _pCurrent{ &_initial };
            mutex                _mutex{};
            /**
             * @brief 갈아 끼운 표 전부입니다. 지난 표는 놓지 않는다 — 읽는 쪽이 잡은 표의 참조(`getRootFolderPath` 의 `const AbsolutePath&` 따위)가 이 객체가 사는 동안 유효해야 한다.
             * @details 표는 기동 · 설정 로드 · 호스트 타깃 때만 새로 생겨 몇 개뿐이다.
             */
            vector<unique_ptr<Table>> _listPublished SW_GUARDED_BY( _mutex ){};
        };

        /** @brief 푼 경로 캐시입니다. 원문 id → 디스크 경로("없음" 포함). 제 잠금을 가진다. */
        class ResolvedPathCache
        {
        public:
            /**
             * @brief 해석을 시작한 때의 세대입니다. 저장은 이 값을 들고서만 할 수 있습니다(`store`) — 해석하는 동안 검색 목록이 바뀌었으면(`clear`) 옛 목록으로 푼
             *        결과를 새 캐시에 넣지 않는다. 못 찾은 조회(`find`)가 준다.
             */
            struct Generation
            {
                uint64 _layoutGeneration{ 0 };
                uint64 _creationEpoch{ 0 };
                uint64 _removalEpoch{ 0 };
            };

            /** @brief 조회 한 번의 답입니다. `_bHit` 이면 `_path` 가 답(비면 "없음")이고, 아니면 디스크에서 푼 뒤 `_generation` 과 함께 저장한다. */
            struct Lookup
            {
                AbsolutePath _path{};
                Generation   _generation{};
                bool         _bHit{ false };
            };

            /** @brief 캐시에서 찾습니다. 기억한 뒤 파일이 만들어졌거나(음성 칸) 지워진(양성 칸) 낡은 칸은 없는 것으로 칩니다. */
            Lookup find( const string& cacheKey ) const
            {
                Lookup             lookup;
                scoped_lock<mutex> lock( _mutex );
                lookup._generation = Generation{ _layoutGeneration, FileUtil::getCreationEpoch(), FileUtil::getRemovalEpoch() };
                const auto it      = _mapEntry.find( cacheKey );
                if ( it == _mapEntry.end() || it->second._epoch != selectEpoch( it->second._path, lookup._generation ) )
                    return lookup; // 기억한 뒤 파일이 만들어지거나 지워졌으면 다시 훑는다
                lookup._path = it->second._path;
                lookup._bHit = true;
                return lookup;
            }

            /** @brief 푼 결과(@p path 가 비면 "없음")를 저장합니다. @p generation 의 검색 목록 세대가 이미 낡았으면 저장하지 않습니다. */
            void store( string&& cacheKey, const AbsolutePath& path, const Generation& generation )
            {
                const ScopedMemoryTag   memoryScope{ kMemoryTag };
                const CacheStatsHandle& stats = getStats(); // 처음 부르면 로그를 쓸 수 있다 — 잠그기 전에 받는다
                scoped_lock<mutex>      lock( _mutex );
                if ( generation._layoutGeneration != _layoutGeneration )
                    return;
                const bool bMissing = path.empty();
                auto       it       = _mapEntry.find( cacheKey );
                if ( it == _mapEntry.end() )
                {
                    if ( bMissing && _missingCount >= kMaxMissingEntries )
                        return;
                    it = _mapEntry.try_emplace( std::move( cacheKey ) ).first;
                    stats.addItemCount( 1 );
                }
                else if ( it->second._path.empty() )
                {
                    --_missingCount;
                }
                it->second._path  = path;
                it->second._epoch = selectEpoch( path, generation );
                if ( bMissing )
                    ++_missingCount;
            }

            /** @brief 칸과 그 저장소를 모두 놓고 세대를 올립니다. */
            void clear()
            {
                const CacheStatsHandle& stats = getStats();
                scoped_lock<mutex>      lock( _mutex );
                // `clear()` 는 버킷 · 밀집 배열을 남긴다 — 검색 목록이 바뀐 뒤의 캐시가 자란 만큼 남지 않게 저장소까지 놓는다. 끝의 반납은 이 객체의 소멸이 한다.
                // 세대를 올려, 이 순간 이전의 검색 목록으로 풀던 호출이 결과를 새 캐시에 넣지 못하게 한다(`store`).
                ++_layoutGeneration;
                stats.addItemCount( -static_cast<int64>( _mapEntry.size() ) );
                stats.recordClear();
                _mapEntry     = unordered_map<string, Entry>{};
                _missingCount = 0;
            }

            /** @brief 캐시의 계측 칸입니다(`AssetPath`: 적중 = 캐시가 답함, 실패 = 디스크를 훑음). 계측 레지스트리의 손잡이라 객체 상태가 아니다. */
            static const CacheStatsHandle& getStats()
            {
                static const CacheStatsHandle s_stats = CacheStats::getOrCreate( "AssetPath" );
                return s_stats;
            }
            /** @brief 음성 결과의 계측 칸입니다(`AssetPathMissing`: 적중 = 기억한 "없음" 으로 답함, 실패 = 디스크를 훑었더니 없었음). 실패가 많고 적중이 적으면 음성 캐시가 헛돈다. */
            static const CacheStatsHandle& getMissingStats()
            {
                static const CacheStatsHandle s_stats = CacheStats::getOrCreate( "AssetPathMissing" );
                return s_stats;
            }

        private:
            /**
             * @brief 한 칸입니다. `_path` 가 비면 "디스크에 없다" 를 기억한 칸(음성 결과)입니다.
             * @details 없는 파일은 나중에 생길 수 있으므로 음성 칸은 기억한 때의 `FileUtil::getCreationEpoch` 가 지금과 같은 동안만 믿는다. 있는 파일은 나중에 지워질 수 있으므로
             *          양성 칸은 기억한 때의 `FileUtil::getRemovalEpoch` 가 지금과 같은 동안만 믿는다(`_epoch` 는 칸의 종류에 맞는 쪽 값이다). 이 프로세스가 파일을 만들면(지우면)
             *          에포크가 올라 모든 음성(양성) 칸이 한꺼번에 낡는다. 검색 목록이 바뀔 때(`clear`)는 모든 칸을 버린다.
             */
            struct Entry
            {
                AbsolutePath _path{};
                uint64       _epoch{ 0 };
            };

            /** @brief 칸이 믿을 만한지 가르는 에포크입니다. 음성 칸(@p path 가 빔)은 만든 횟수, 양성 칸은 지운 횟수입니다. */
            static uint64 selectEpoch( const AbsolutePath& path, const Generation& generation ) { return path.empty() ? generation._creationEpoch : generation._removalEpoch; }

            /** @brief 할당 태그입니다 — 캐시는 에셋 색인의 몫이라 부르는 쪽(스플래시 · 모듈 · 워커)의 태그가 아니다(재해시가 어디서 일어나든). */
            static constexpr MemoryTag kMemoryTag = MemoryTag::Asset;
            /** @brief "없음" 칸의 상한입니다. 없는 이름은 바깥 글(모드 · 콘솔 · 데이터 오타)이 끝없이 만들 수 있다. 넘으면 기억하지 않고 매번 훑는다. */
            static constexpr uint32 kMaxMissingEntries = 4096;

            mutable mutex                          _mutex{};
            uint32 _missingCount                   SW_GUARDED_BY( _mutex ){ 0 }; ///< "없음" 칸 수
            unordered_map<string, Entry> _mapEntry SW_GUARDED_BY( _mutex ){};
            uint64 _layoutGeneration               SW_GUARDED_BY( _mutex ){ 0 }; ///< 검색 목록 · 루트 · 마운트가 바뀔 때마다 오른다
        };

        /** @brief 에셋 id 하나가 가리키는 디스크 자리입니다 — 도메인 루트 폴더와 그 아래 키(빈 키는 도메인 루트 자신). */
        struct DomainLocation
        {
            AbsolutePath _root;
            string       _key;

            /** @brief 가리키는 디스크 경로입니다. */
            AbsolutePath makePath() const { return _root.join( _key ); }
        };

        /** @brief `mountDiskDomain` 으로 붙인 디스크 도메인 목록입니다. 제 잠금을 가진다. */
        class DiskDomainTable
        {
        public:
            /** @brief 붙인 것이 없으면 true 입니다. 잠그지 않는다 — id 를 정규화하기 전에 묻는다. */
            bool empty() const { return _count.load( std::memory_order_acquire ) == 0; }
            /** @brief 붙이고 뗄 때마다 오르는 세대입니다. */
            uint64 getGeneration() const { return _generation.load( std::memory_order_acquire ); }

            /** @brief @p domain(소문자)을 @p folder 에 붙입니다. 이미 같은 이름이 있으면 바꾸지 않고 그 폴더를 돌려준다(새로 붙였으면 없음). */
            [[nodiscard]] optional<AbsolutePath> add( const string& domain, const AbsolutePath& folder )
            {
                scoped_lock<mutex>   lock{ _mutex };
                const Mounted* const pMounted = VectorUtil::findIf( _listMounted, [&domain]( const Mounted& mounted )
                { return mounted._domain == domain; } );
                if ( pMounted != nullptr )
                    return pMounted->_folder;
                _listMounted.push_back( Mounted{ domain, folder } );
                markChangedLocked();
                return nullopt;
            }

            /** @brief @p domain 을 뗍니다. 붙어 있지 않았으면 false 입니다. */
            [[nodiscard]] bool remove( const string& domain )
            {
                scoped_lock<mutex> lock{ _mutex };
                const size_t       previousCount = _listMounted.size();
                VectorUtil::removeIf( _listMounted, [&domain]( const Mounted& mounted )
                { return mounted._domain == domain; } );
                if ( _listMounted.size() == previousCount )
                    return false;
                markChangedLocked();
                return true;
            }

            /** @brief 소문자 id 의 첫 성분이 붙인 도메인이면 그 폴더와 나머지 키입니다. */
            [[nodiscard]] optional<DomainLocation> find( string_view lowerRel ) const
            {
                // 도메인 이름만인 id(`testproject`)는 그 폴더 자신이다 — 콘텐츠 트리의 도메인(`engine` · `game`)이 빈 키로 뿌리를 가리키는 것과 같다.
                const size_t firstSlash    = lowerRel.find( '/' );
                const bool   bNoDomainPart = firstSlash == 0 || lowerRel.empty();
                if ( empty() || bNoDomainPart )
                    return nullopt;
                const string_view  domain = lowerRel.substr( 0, firstSlash );
                const string       key    = firstSlash == string_view::npos ? string{} : string( lowerRel.substr( firstSlash + 1 ) );
                scoped_lock<mutex> lock{ _mutex };
                for ( const Mounted& mounted : _listMounted )
                {
                    if ( mounted._domain == domain )
                        return DomainLocation{ mounted._folder, key };
                }
                return nullopt;
            }

            /** @brief 절대 경로 @p absolutePath 가 붙인 디스크 도메인 폴더 아래면 그 도메인의 id(`<도메인>/<폴더 아래 경로>`)입니다. */
            [[nodiscard]] optional<string> findMountedID( const DiskPath& absolutePath ) const
            {
                scoped_lock<mutex> lock{ _mutex };
                for ( const Mounted& mounted : _listMounted )
                {
                    string relative;
                    if ( PathUtil::tryMakePathUnderRoot( mounted._folder.str(), absolutePath.str(), relative ) ) // 대소문자는 OS 규칙
                        return AssetPaths::makeAssetID( mounted._domain, relative );
                }
                return nullopt;
            }

            /** @brief 붙인 도메인 이름을 붙인 순서로 더합니다. */
            void collectDomains( vector<string>& outListDomain ) const
            {
                scoped_lock<mutex> lock{ _mutex };
                for ( const Mounted& mounted : _listMounted )
                {
                    outListDomain.push_back( mounted._domain );
                }
            }

        private:
            struct Mounted
            {
                string       _domain; ///< 소문자 도메인 이름(`/` 없음)
                AbsolutePath _folder; ///< 디스크 폴더(끝 `/` 없음)
            };

            void markChangedLocked() SW_REQUIRES_LOCK( _mutex )
            {
                _count.store( static_cast<uint32>( _listMounted.size() ), std::memory_order_release );
                _generation.fetch_add( 1, std::memory_order_release );
            }

        private:
            mutable mutex                _mutex{};
            atomic<uint32>               _count{ 0 }; ///< `_listMounted` 의 크기. 0 이면 id 정규화 · 잠금 없이 "없음" 이다
            vector<Mounted> _listMounted SW_GUARDED_BY( _mutex ){};
            atomic<uint64>               _generation{ 0 };
        };

        /** @brief 같은 id 가 다른 결과로 읽히게 바뀐 기록(`markReadContextChanged`)입니다. 제 잠금을 가진다. */
        class ReadContextHistory
        {
        public:
            uint64 getRevision() const { return _revision.load( std::memory_order_acquire ); }

            bool isChanged( const string& key, uint64 sinceRevision ) const
            {
                scoped_lock<mutex> lock{ _mutex };
                const auto         it = _mapKeyToRevision.find( key );
                return it != _mapKeyToRevision.end() && it->second > sinceRevision;
            }

            void record( const vector<string>& listKey )
            {
                scoped_lock<mutex> lock{ _mutex };
                const uint64       revision = _revision.fetch_add( 1, std::memory_order_acq_rel ) + 1;
                for ( const string& key : listKey )
                {
                    _mapKeyToRevision[key] = revision;
                }
            }

        private:
            mutable mutex                                   _mutex{};
            unordered_map<string, uint64> _mapKeyToRevision SW_GUARDED_BY( _mutex ){}; ///< 문맥 키 → 마지막으로 바뀐 번호
            atomic<uint64>                                  _revision{ 0 };
        };

        PathTables         _tables{};
        ResolvedPathCache  _pathCache{};
        DiskDomainTable    _diskDomains{};
        ReadContextHistory _readContextHistory{};

        DiskDomainUnmountedEvent                                                       _onDiskDomainUnmounted{};    ///< 떼기 알림(`unmountDiskDomain` 이 잠금 밖에서 부른다)
        DiskContentFileSource                                                          _diskFileSource{};           ///< 데스크톱의 기본 소스
        Subscription::Target<const IContentFileSource, Subscription::Capacity::Single> _fileSourceTarget{};         ///< 건 소스(`setFileSource`). 읽기 스레드가 잠금 없이 읽는다
        Subscription                                                                   _createRuleSubscription{};   ///< 콘텐츠 트리의 새 이름은 소문자(`initialize` 가 건다, 이 객체와 함께 걷힌다)
        Subscription                                                                   _checkoutRuleSubscription{}; ///< 콘텐츠 트리의 읽기 전용은 체크아웃하지 않은 파일(`initialize` 가 건다)
        atomic<int32>                                                                  _cookSessionDepth{ 0 };      ///< 열린 `CookSession` 수(`openCookSession`)
        bool                                                                           _bInitialized{ SW_FALSE };   ///< `initialize()` 가 성공했는지(소유자가 직렬 구간에서만 쓴다)

        /**
         * @brief 전역 ID(붙인 디스크 도메인 · 작업 도메인 · `engine/…` · `dev/game/…` 같은 콘텐츠 도메인)를 도메인 루트로 매핑합니다.
         * @param lowerRel normalizePath 한 상대 키
         * @return 알려진 전역 ID 이고 그 루트가 있으면 도메인 루트와 그 아래 키입니다(도메인 이름만 있으면 빈 키).
         */
        [[nodiscard]] optional<DomainLocation> mapGlobalIDToRoot( string_view lowerRel ) const
        {
            // 0. 붙인 디스크 도메인(`mountDiskDomain`)은 콘텐츠 루트와 무관하게 그 폴더로 푼다.
            const bool bAssetID = lowerRel.empty() == false && PathUtil::isAbsolutePath( lowerRel ) == false;
            if ( bAssetID )
            {
                optional<DomainLocation> mounted = _diskDomains.find( lowerRel );
                if ( mounted.has_value() )
                    return mounted;
            }
            // 에셋 id 구간 판정은 접은 키 형식으로 한다(`PathKey` — 이미 접은 글이라 다시 접어도 같다).
            const PathKey key = PathUtil::normalizePath( lowerRel );
            // 작업 도메인은 실행 뿌리 아래다(`getScratchFolderPath`) — 처음 쓸 때 생기는 폴더라 아직 없어도 도메인이다(빈 트리의 첫 쓰기가 상대 키로 거절되지 않게).
            const string_view scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
            if ( bAssetID && key.isAtOrUnderComponent( scratchDomain ) )
                return DomainLocation{ AssetPaths::getScratchFolderPath(), key.getSuffixAfterComponent( scratchDomain ) };

            const AbsolutePath&                         contentRoot = _tables.get()._contentRootFolderPath;
            const optional<AssetPathsInternal::IDParts> parts       = AssetPathsInternal::splitAssetID( lowerRel );
            if ( contentRoot.empty() || parts.has_value() == false )
                return nullopt;
            // 도메인 이름만이면(`engine`) 그 도메인 루트다(빈 키).
            DomainLocation location{ contentRoot.join( AssetPathsInternal::makeTypeFolder( *parts ) ), string( parts->_relative ) };
            return FileUtil::isFolder( location._root ) ? optional<DomainLocation>{ std::move( location ) } : nullopt;
        }

        /**
         * @brief 콘텐츠 도메인 루트 @p root 의 키 @p key 를 덮는 층(쿠킹 폴더 → 대상 플랫폼의 전용 파일)의 같은 에셋 id 자리에서 찾습니다. @p root 가 콘텐츠 뿌리 밖(붙인 도메인 · 작업 도메인)이거나
         *        그 자리에 파일이 없으면 빈 경로입니다. 폴더는 덮지 않는다(쿠킹 폴더에도 같은 이름의 폴더가 생겨 폴더 id 가 산출물 쪽으로 풀린다).
         * @details 찾는 차례는 쿠킹 폴더 → 플랫폼 전용 → 콘텐츠 루트다. 언리얼 pak 마운트 우선순위(패치 pak 이 같은 경로를 덮는다)와 같고, 유니티 Library 처럼 산출물을 원본과 다른 폴더에 둔다.
         */
        static AbsolutePath findInOverlays( const PathTables::Table& table, const AbsolutePath& root, string_view key )
        {
            if ( table._contentRootFolderPath.empty() )
                return {};
            const string assetID = AssetPaths::toContentAssetID( table._contentRootFolderPath, root.join( key ).str() );
            if ( assetID.empty() || AssetPaths::isScratchAssetID( assetID ) )
                return {};
            if ( table._cookedOverlayFolder.empty() == false )
            {
                AbsolutePath cooked = table._cookedOverlayFolder.join( assetID );
                if ( FileUtil::isRegularFile( cooked ) )
                    return cooked;
            }
            return AssetPathsInternal::findPlatformFile( table._contentRootFolderPath, table._targetPlatformID, assetID );
        }

        /**
         * @brief 캐시를 보지 않고 @p assetID(접은 글 @p lowerFile)를 디스크에서 풉니다. @p bOverlay 면 콘텐츠 루트 자리마다 덮는 층(`findInOverlays`)을 먼저 본다.
         * @return 찾은 경로입니다. 없으면 빈 경로입니다.
         */
        AbsolutePath resolveLoose( [[maybe_unused]] string_view assetID, const string& lowerFile, bool bOverlay ) const
        {
            const PathTables::Table&       table = _tables.get(); // 표 하나를 잡아 그 안에서 읽는다
            AbsolutePath                   found;
            const optional<DomainLocation> location = mapGlobalIDToRoot( lowerFile );
            if ( location.has_value() )
            {
                found = bOverlay ? findInOverlays( table, location->_root, location->_key ) : AbsolutePath{};
                if ( found.empty() )
                    found = AssetPathsInternal::findUnderRoot( location->_root, location->_key );
#if defined( SW_PLATFORM_POSIX )
                // 대소문자를 가리는 파일시스템: 소문자 키로 못 찾았으면 원래 표기로 다시 찾는다. 키는 접은 글의 끝 조각이라 같은 길이로 원문에서 뗀다 —
                // 붙인 디스크 도메인은 `scratch/raw` 처럼 `/` 를 담을 수 있어 첫 `/` 뒤를 키로 볼 수 없다. 접기가 글 길이를 바꿨으면(`./` 를 뗐다) 원문 표기를 맞출 수 없어 다시 찾지 않는다.
                const string raw       = PathUtil::normalizeSeparators( assetID );
                const bool   bRetryRaw = found.empty() && lowerFile != assetID && raw.size() == lowerFile.size();
                if ( bRetryRaw )
                {
                    const string rawKey = raw.substr( raw.size() - location->_key.size() );
                    found               = AssetPathsInternal::rejectUppercaseContentFile( assetID, AssetPathsInternal::findUnderRoot( location->_root, rawKey ) );
                }
                // 붙인 디스크 도메인의 폴더는 대소문자가 섞일 수 있고, 기록해 둔 id(쿠킹 입력 등)는 소문자뿐이라 원래 표기가 없다 — 폴더를 훑어 소문자가 같은 항목으로 푼다.
                // 콘텐츠 트리의 도메인은 소문자 규칙이라 훑지 않는다(없는 파일을 묻는 호출이 훑기를 부르지 않게).
                if ( found.empty() )
                {
                    const optional<DomainLocation> mounted = _diskDomains.find( lowerFile );
                    if ( mounted.has_value() )
                    {
                        const AbsolutePath hit = FileUtil::findPathIgnoringCase( mounted->_root, mounted->_key );
                        if ( hit.empty() == false && FileUtil::exists( hit ) )
                            found = hit;
                    }
                }
#endif
                return found;
            }
            for ( const AbsolutePath& root : table._listAssetFolder )
            {
                found = bOverlay ? findInOverlays( table, root, lowerFile ) : AbsolutePath{};
                if ( found.empty() )
                    found = AssetPathsInternal::findUnderRoot( root, lowerFile );
                if ( found.empty() == false )
                    return found;
            }
#if defined( SW_PLATFORM_POSIX )
            if ( lowerFile != assetID )
                found = AssetPathsInternal::rejectUppercaseContentFile( assetID, AssetPathsInternal::findAmongRoots( table._listAssetFolder, assetID ) );
#endif
            return found;
        }
    };

    AssetPaths::AssetPaths()
        : _pState{ make_unique<State>() }
    {
    }

    AssetPaths::~AssetPaths() = default; // `State` 가 여기서 완전한 형식이다

    bool AssetPaths::openCookSession( const AbsolutePath& cookedFolder )
    {
        AssetPathsInternal::assertSerialPhase( "openCookSession" );
        const AbsolutePath  folder  = cookedFolder.empty() ? AbsolutePath{} : cookedFolder.join( {} );
        const AbsolutePath& root    = _pState->_tables.get()._contentRootFolderPath;
        const AbsolutePath& current = _pState->_tables.get()._cookedOverlayFolder;
        if ( folder.empty() )
        {
            SW_LOG_ERROR_ID( "AssetPaths.CookedFolderMissing", "Cannot open a cook session - the cooked folder is not an absolute path" );
            return false;
        }
        // 콘텐츠 루트 안의 쿠킹 폴더는 원본 트리를 둘로 보이게 한다(쿠킹본이 원본 훑기에 섞인다).
        if ( root.empty() == false && PathUtil::isPathUnderRoot( root.str(), folder.str(), RootInclusion::IncludeRoot ) )
        {
            SW_LOG_ERROR_ID( "AssetPaths.CookedFolderInsideContentRoot", "Cannot open a cook session - the cooked folder '%#' is inside the content root", folder.str() );
            return false;
        }
        if ( _pState->_cookSessionDepth.load( std::memory_order_acquire ) > 0 )
        {
            if ( current.isSamePath( folder ) == false )
            {
                SW_LOG_ERROR_ID( "AssetPaths.CookedFolderConflict", "Cannot open a cook session over '%#' - the open session covers '%#'", folder.str(), current.str() );
                return false;
            }
            _pState->_cookSessionDepth.fetch_add( 1, std::memory_order_acq_rel );
            return true;
        }
        _pState->_tables.publish( [&folder]( State::PathTables::Table& table )
        { table._cookedOverlayFolder = folder; } );
        clearPathCache();
        _pState->_cookSessionDepth.fetch_add( 1, std::memory_order_acq_rel );
        return true;
    }

    void AssetPaths::closeCookSession()
    {
        AssetPathsInternal::assertSerialPhase( "closeCookSession" );
        if ( _pState->_cookSessionDepth.load( std::memory_order_acquire ) <= 0 )
        {
            SW_LOG_ERROR_ID( "AssetPaths.CookSessionNotOpen", "Cannot close a cook session - none is open" );
            return;
        }
        if ( _pState->_cookSessionDepth.fetch_sub( 1, std::memory_order_acq_rel ) != 1 )
            return;
        _pState->_tables.publish( []( State::PathTables::Table& table )
        { table._cookedOverlayFolder = AbsolutePath{}; } );
        clearPathCache();
    }

    bool AssetPaths::isCookSessionOpen() const
    {
        return _pState->_cookSessionDepth.load( std::memory_order_acquire ) > 0;
    }

    uint64 AssetPaths::getReadContextRevision() const
    {
        return _pState->_readContextHistory.getRevision();
    }

    bool AssetPaths::isReadContextChanged( const string& key, uint64 sinceRevision ) const
    {
        return _pState->_readContextHistory.isChanged( key, sinceRevision );
    }

    void AssetPaths::markReadContextChanged( const vector<string>& listKey )
    {
        _pState->_readContextHistory.record( listKey );
    }

    AssetPaths::DomainParts AssetPaths::parseDomain( string_view assetID )
    {
        const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
        if ( parts.has_value() )
            return parts->_relative.empty() ? DomainParts{ {}, assetID } : DomainParts{ parts->_domain, parts->_relative };
        const size_t firstSlash = assetID.find( '/' );
        if ( firstSlash == string_view::npos )
            return DomainParts{ {}, assetID };
        return DomainParts{ assetID.substr( 0, firstSlash ), assetID.substr( firstSlash + 1 ) };
    }

    string_view AssetPaths::getDomainName( AssetDomainRole role )
    {
        SW_ASSERT( static_cast<size_t>( role ) < SW_COUNT_OF( AssetPathsInternal::kArrRoleRow ) );
        return AssetPathsInternal::kArrRoleRow[static_cast<size_t>( role )]._name;
    }

    bool AssetPaths::isScratchAssetID( string_view assetID )
    {
        const string_view scratchDomain = getDomainName( AssetDomainRole::Scratch );
        return StringUtil::equals( assetID, scratchDomain, TextCase::IgnoreCase ) || isUnderDomain( assetID, scratchDomain );
    }

    string AssetPaths::toContentAssetID( const AbsolutePath& contentRoot, string_view diskPath )
    {
        string              relative;
        const AbsolutePath& scratchFolder = getScratchFolderPath();
        if ( scratchFolder.empty() == false && PathUtil::tryMakePathUnderRoot( scratchFolder.str(), diskPath, relative ) )
            return PathUtil::joinPath( getDomainName( AssetDomainRole::Scratch ), relative );
        if ( contentRoot.empty() || PathUtil::tryMakePathUnderRoot( contentRoot.str(), diskPath, relative ) == false )
            return {};
        return AssetPathsInternal::makeAssetID( relative );
    }

    string_view AssetPaths::findUnderDomain( string_view assetID, string_view domain )
    {
        const bool bUnder = assetID.size() > domain.size() + 1 && ( assetID[domain.size()] == '/' || assetID[domain.size()] == '\\' ) &&
                            StringUtil::startsWith( assetID, domain, TextCase::IgnoreCase );
        return bUnder ? assetID.substr( domain.size() + 1 ) : string_view{};
    }

    ContentRootType AssetPaths::findRootType( string_view assetID )
    {
        using Layout                             = AssetPathsInternal;
        const string_view            scratchRest = findUnderDomain( assetID, getDomainName( AssetDomainRole::Scratch ) );
        string_view                  rest        = scratchRest.empty() ? assetID : scratchRest;
        const string_view            head        = Layout::popComponent( rest );
        const Layout::TypeRow* const pType       = VectorUtil::findIf( Layout::kArrTypeRow, [head]( const Layout::TypeRow& row )
        { return Layout::isMark( head, row._prefix ); } );
        return pType == nullptr ? ContentRootType::Authored : pType->_type;
    }

    vector<string> AssetPaths::collectReferenceDomains()
    {
        vector<string> listDomain;
        for ( const AssetPathsInternal::DomainRow& row : AssetPathsInternal::kArrDomainRow )
        {
            listDomain.emplace_back( row._name );
        }
        listDomain.emplace_back( SW_CONTENT_DLC_DOMAIN );
        listDomain.emplace_back( AssetPathsInternal::getTypeRow( ContentRootType::Development )._prefix );
        return listDomain;
    }

    bool AssetPaths::isSearchDomain( string_view domain )
    {
        const string_view name = AssetPathsInternal::stripDevelopmentPrefix( domain );
        return AssetPathsInternal::findDomainRow( name ) != nullptr || AssetPathsInternal::isMark( name, SW_CONTENT_DLC_DOMAIN );
    }

    string AssetPaths::findDLCDomain( string_view assetID )
    {
        const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
        if ( parts.has_value() == false || parts->_dlcName.empty() )
            return {};
        return PathUtil::joinPath( SW_CONTENT_DLC_DOMAIN, StringUtil::toLower( parts->_dlcName ) );
    }

    bool AssetPaths::isDLCPack( string_view packRoot )
    {
        const string dlcDomain = findDLCDomain( packRoot );
        return dlcDomain.empty() == false && StringUtil::equals( dlcDomain, PathRules::trimTrailingSlashes( packRoot ), TextCase::IgnoreCase );
    }

    AbsolutePath AssetPaths::joinContentPath( const AbsolutePath& contentRoot, string_view assetID )
    {
        if ( isScratchAssetID( assetID ) )
            return getScratchFolderPath().join( findUnderDomain( assetID, getDomainName( AssetDomainRole::Scratch ) ) );
        const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
        if ( contentRoot.empty() || parts.has_value() == false )
            return {};
        return contentRoot.join( AssetPathsInternal::makeTypeFolder( *parts ) ).join( parts->_relative );
    }

    AbsolutePath AssetPaths::findPlatformContentPath( const AbsolutePath& contentRoot, string_view platformID, string_view assetID )
    {
        AbsolutePath platformPath = AssetPathsInternal::findPlatformFile( contentRoot, platformID, assetID );
        return platformPath.empty() ? joinContentPath( contentRoot, assetID ) : platformPath;
    }

    bool AssetPaths::collectPlatformFiles( const AbsolutePath& contentRoot, string_view platformID, string_view domain, vector<PlatformFile>& outListFile )
    {
        outListFile.clear();
        const optional<AssetPathsInternal::IDParts> parts        = AssetPathsInternal::splitAssetID( domain );
        const bool                                  bHasPlatform = contentRoot.empty() == false && platformID.empty() == false && parts.has_value() && parts->_type != ContentRootType::Source;
        if ( bHasPlatform == false )
            return true;
        const AbsolutePath platformFolder = contentRoot.join( AssetPathsInternal::makeTypeFolder( *parts, platformID ) );
        if ( FileUtil::isFolder( platformFolder ) == false )
            return true;
        vector<AbsolutePath> listPath;
        if ( FileUtil::collectFiles( platformFolder, "", listPath, ScanDepth::Recursive ) == false )
            return false;
        bool bAllBased = true;
        for ( const AbsolutePath& path : listPath )
        {
            string relative;
            if ( PathUtil::tryMakePathUnderRoot( platformFolder.str(), path.str(), relative ) == false )
                continue;
            string assetID = makeAssetID( domain, relative );
            if ( FileUtil::isRegularFile( joinContentPath( contentRoot, assetID ) ) == false )
            {
                SW_LOG_ERROR_ID( "AssetPaths.PlatformFileWithoutBase", "플랫폼 전용 파일 '%#' 에 기본 파일이 없습니다. 다른 플랫폼에서 '%#' 가 풀리지 않으니 같은 도메인에 기본 파일을 두세요", path.str(), assetID );
                bAllBased = false;
                continue;
            }
            outListFile.push_back( PlatformFile{ std::move( assetID ), path } );
        }
        return bAllBased;
    }

    optional<AbsolutePath> AssetPaths::findContentRoot( const DiskPath& diskPath, string_view assetID )
    {
        string tail;
        if ( isScratchAssetID( assetID ) )
        {
            tail = assetID;
        }
        else
        {
            const optional<AssetPathsInternal::IDParts> parts = AssetPathsInternal::splitAssetID( assetID );
            if ( parts.has_value() == false )
                return nullopt;
            tail = PathUtil::joinPath( AssetPathsInternal::makeTypeFolder( *parts ), parts->_relative );
        }
        const string_view path = diskPath.str();
        if ( path.size() <= tail.size() + 1 )
            return nullopt;
        return FileUtil::toDiskPath( path.substr( 0, path.size() - tail.size() - 1 ) );
    }

    expected<void> AssetPaths::validateLowercaseAssetName( string_view diskPath )
    {
        // 에셋 id 는 소문자이고 디스크 이름이 곧 id 다 — 대문자 이름은 리눅스에서 id 로 다시 찾지 못하고 Windows 에서는 소문자 파일과 겹친다.
        string     relative;
        const bool bUnder = PathUtil::tryMakePathUnderRoot( ProcessRoots::get()._content.str(), diskPath, relative );
        if ( bUnder == false )
            return {}; // 콘텐츠 뿌리 밖(산출물 · 다른 붙인 디스크 도메인 · 임시 폴더)은 이 규칙이 아니다
        const bool bUppercase = ContainerUtil::containsIf( relative, []( utf8 ch )
        { return CharUtil::isUpper( ch ); } );
        if ( bUppercase )
            return unexpected( Error{ Error::Type::InvalidArgument, "a new file under Content/ must be lowercase - asset ids are lowercase (name it through toDiskPath / normalizeAssetID)", relative } );
        return {};
    }

    bool AssetPaths::isUnderSourceControl( string_view diskPath )
    {
        return PathUtil::isPathUnderRoot( ProcessRoots::get()._content.str(), diskPath, RootInclusion::IncludeRoot ); // 밖(산출물 · 빌드 · 임시 폴더)의 읽기 전용은 잠금이 아니다
    }

    bool AssetPaths::initialize( const vector<string>& listBasePriority )
    {
        // 콘텐츠 트리에 새로 생기는 이름은 소문자 — 쓰기 경로 하나가 막는다(입구마다 접는 것을 잊어도 대문자 파일이 생기지 않는다). 다시 불려도 한 번만 건다.
        if ( _pState->_createRuleSubscription.isActive() == false )
            _pState->_createRuleSubscription = FileWritePolicy::registerCreateRule( &AssetPaths::validateLowercaseAssetName );
        // 콘텐츠 트리의 읽기 전용 파일은 체크아웃하지 않은 파일이다 — 지우기 · 옮기기 · 덮는 복사가 모두 Core 입구에서 거절된다(임포트 정리 · 옮기기 · 삭제가 따로 묻지 않는다).
        if ( _pState->_checkoutRuleSubscription.isActive() == false )
            _pState->_checkoutRuleSubscription = FileWritePolicy::registerCheckoutRule( &AssetPaths::isUnderSourceControl );
        // `_bInitialized` 는 "시작했다" 가 아니라 "성공했다" 를 뜻한다 — 루트를 못 찾아 false 로 나가면 다음 호출이 다시 찾는다.
        // 예전에는 프로세스 정적이라 `call_once` 로 막았다. 이제 부르는 쪽은 이 객체의 소유자 하나(기동의 직렬 구간)라 겹치지 않는다.
        if ( _pState->_bInitialized )
            return true;
        clearPathCache();

        // 루트는 실행 파일 위치로 한 번 정한 것이다(`ProcessRoots`) - 작업 폴더에서 위로 찾지 않는다(작업 폴더를 바꾸고 띄우면 다른 저장소를 열었다).
        const AbsolutePath rootPath = ProcessRoots::get()._project;
        SW_LOG_INFO_ID( "AssetPaths.RootFolder", "RootFolder : %#", rootPath.str() );
        // Content/ 최상위 루트. 모든 도메인은 이 아래에서 이름으로 푼다.
        // 패키지에는 `Content` 가 없다(팩만) - 그때 느슨한 콘텐츠 루트는 비어 있다.
        const AbsolutePath contentRootFolderPath = FileUtil::isFolder( ProcessRoots::get()._content ) ? ProcessRoots::get()._content : AbsolutePath{};

        vector<string> listSearchPriority = _pState->_tables.get()._listSearchPriority;
        if ( listSearchPriority.empty() )
        {
            // 설정을 읽기 전이라 소유자가 베이크한 설정 사본의 검색 순서를 넘긴다. 실행 중 값은 `AssetManager::ContentMount::mountContent` 가 다시 넣는다.
            if ( listBasePriority.empty() )
            {
                SW_LOG_ERROR_ID( "AssetPaths.SearchPriorityMissing", "AssetPaths::initialize got no asset search priority - no asset can be found" );
                return false; // 플래그를 켜지 않고 false 를 반환한다.
            }
            listSearchPriority = listBasePriority;
        }

        // 루트 · 우선순위 · 검색 루트를 한 표로 한 번에 갈아 끼운다(읽는 쪽이 새 루트와 옛 검색 루트를 섞어 보지 않는다). 기동 때는 게임 프리셋 전이라 활성 팩이 없다.
        vector<AbsolutePath> listAssetFolder = AssetPathsInternal::makeAssetFolders( contentRootFolderPath, listSearchPriority );
        _pState->_tables.publish( [&]( State::PathTables::Table& table )
        {
            table._contentRootFolderPath = contentRootFolderPath;
            table._listSearchPriority    = std::move( listSearchPriority );
            table._listAssetFolder       = std::move( listAssetFolder );
        } );
        clearPathCache();

        // 여기까지 와야 상태가 모두 채워진 것이다.
        _pState->_bInitialized = SW_TRUE;
        return true;
    }

    bool AssetPaths::isInitialized() const
    {
        return _pState->_bInitialized;
    }

    optional<DiskPath> AssetPaths::findLooseFile( string_view assetID ) const
    {
        // 에셋 id 만 받는다 - 디스크 경로를 받아 있으면 그대로 돌려주던 길은 "id 인가 디스크 경로인가" 를 추측하게 했다(디스크 경로는 `AbsolutePath::tryMake`).
        // 루트 밖으로 나가는 id 는 풀지 않는다(`readAssetCommon` 과 같은 규칙).
        const bool bUnderRoot = assetID.empty() == false && PathUtil::isAbsolutePath( assetID ) == false && PathUtil::hasParentComponent( assetID ) == false;
        if ( bUnderRoot == false || AssetPathsInternal::hasForbiddenIDChar( assetID ) )
            return nullopt;

        using PathCache = State::ResolvedPathCache;
        // 원문 키다 — 해시만 비교하면 충돌한 다른 파일의 경로를 조용히 돌려준다.
        string cacheKey( assetID );

        // 못 찾은 조회가 세대를 준다 — 푸는 동안 검색 목록이 바뀌었거나 파일이 만들어졌으면 이 결과는 낡은 채로 저장되지 못하거나(목록) 다음 조회에서 버려진다(음성).
        PathCache::Lookup lookup = _pState->_pathCache.find( cacheKey );
        if ( lookup._bHit )
        {
            PathCache::getStats().recordHit();
            if ( lookup._path.empty() )
                PathCache::getMissingStats().recordHit();
            return lookup._path.empty() ? nullopt : optional<DiskPath>{ std::move( lookup._path ) };
        }
        PathCache::getStats().recordMiss();

        // 쿠킹 폴더를 덮는 동안의 칸은 덮는 층을 켜고 끌 때(`openCookSession` · `closeCookSession` 의 `clearPathCache`) 버려진다. 쿠킹이 새로 쓴 산출물은
        // `FileUtil` 의 만든 횟수가 올라 "없음" 칸이 낡는다. 파일 감시(`FileChangeWatcher`)는 콘텐츠 트리만 보지만 쿠킹 폴더는 이 프로세스가 쓰므로 감시가 필요 없다.
        const string lowerFile = PathUtil::normalizePath( assetID ).str();
        AbsolutePath found     = _pState->resolveLoose( assetID, lowerFile, true );

        if ( found.empty() )
            PathCache::getMissingStats().recordMiss();
        // 없음도 저장한다(음성 결과) — 같은 없는 파일을 묻는 호출(선택적 파일 · 팩에만 있는 에셋)이 매번 모든 검색 루트를 훑지 않게.
        _pState->_pathCache.store( std::move( cacheKey ), found, lookup._generation );
        return found.empty() ? nullopt : optional<DiskPath>{ std::move( found ) };
    }

    void AssetPaths::collectLooseFolders( string_view folderID, vector<DiskPath>& outListFolder ) const
    {
        outListFolder.clear();
        const bool bUnderRoot = folderID.empty() == false && PathUtil::isAbsolutePath( folderID ) == false && PathUtil::hasParentComponent( folderID ) == false;
        if ( bUnderRoot == false || AssetPathsInternal::hasForbiddenIDChar( folderID ) )
            return;
        const State& state       = *_pState;
        const string lowerFolder = PathUtil::normalizePath( folderID ).str();
        if ( state.mapGlobalIDToRoot( lowerFolder ).has_value() )
        {
            // 도메인이 정해진 id 는 폴더가 하나다 — 대소문자 처리까지 하는 `findLooseFile` 로 푼다.
            const optional<DiskPath> found = findLooseFile( folderID );
            if ( found.has_value() && FileUtil::isFolder( *found ) )
                outListFolder.push_back( *found );
            return;
        }
        const string rawFolder = PathUtil::normalizeSeparators( folderID );
        for ( const AbsolutePath& root : state._tables.get()._listAssetFolder )
        {
            // 콘텐츠 트리는 소문자 규칙이다. 원래 표기는 대소문자를 가리는 파일시스템에서 소문자로 못 찾았을 때만 본다.
            AbsolutePath found = AssetPathsInternal::findUnderRoot( root, lowerFolder );
            if ( found.empty() && rawFolder != lowerFolder )
                found = AssetPathsInternal::findUnderRoot( root, rawFolder );
            if ( found.empty() == false && FileUtil::isFolder( found ) )
                outListFolder.push_back( std::move( found ) );
        }
    }

    string AssetPaths::toAssetID( const DiskPath& diskPath ) const
    {
        if ( diskPath.empty() )
            return {};
        // `DiskPath` 는 만들 때 `.` · `..` 를 접은 정규형이다 — 글로 되돌려 다시 풀지 않는다(접지 않은 글이면 루트 밖을 안으로 볼 수 있었다).
        const DiskPath& absolutePath = diskPath;
        // 작업 도메인이 먼저다 — 그 폴더는 실행 산출물 폴더 아래라 시나리오가 붙인 `automation` 도메인도 품는다.
        string underScratch;
        if ( PathUtil::tryMakePathUnderRoot( getScratchFolderPath().str(), absolutePath.str(), underScratch ) )
            return makeAssetID( getDomainName( AssetDomainRole::Scratch ), underScratch );
        // 붙인 디스크 도메인(시나리오의 `automation/` 등) 아래면 그 도메인의 id 다 — 에셋 입구는 OS 경로를 받지 않는다.
        optional<string> domainID = _pState->_diskDomains.findMountedID( absolutePath );
        if ( domainID.has_value() )
            return std::move( *domainID );
        const State::PathTables::Table& table     = _pState->_tables.get(); // 표 하나를 잡아 그 안에서 읽는다
        const string                    contentID = toContentAssetID( table._contentRootFolderPath, absolutePath.str() );
        if ( contentID.empty() == false )
            return normalizeAssetID( contentID );
        // 지금 플랫폼의 전용 파일은 기본 파일과 같은 id 다(`findLooseFile` 이 준 경로를 되돌린다). 다른 플랫폼의 것은 이 실행의 에셋이 아니다.
        string     relative;
        const bool bUnderContent = table._contentRootFolderPath.empty() == false && PathUtil::tryMakePathUnderRoot( table._contentRootFolderPath.str(), absolutePath.str(), relative );
        return bUnderContent ? normalizeAssetID( AssetPathsInternal::makeAssetID( relative, table._targetPlatformID ) ) : string{};
    }

    string AssetPaths::normalizeAssetID( string_view text )
    {
        if ( PathUtil::isAbsolutePath( text ) )
            return {}; // 디스크 경로는 id 가 아니다 - 바꾸는 길은 `toAssetID` 하나다
        if ( AssetPathsInternal::hasForbiddenIDChar( text ) )
            return {};
        string id = PathUtil::normalizePath( text ).str();
        while ( StringUtil::startsWith( id, "./" ) )
        {
            id.erase( 0, 2 );
        }
        const bool bUnsafeID = id.empty() || id == "." || id == ".." || StringUtil::startsWith( id, "../" ) || id.find( "/../" ) != string::npos ||
                               StringUtil::endsWith( id, "/.." );
        if ( bUnsafeID )
            id.clear();
        return id;
    }

    string AssetPaths::makeAssetID( string_view domain, string_view domainRelativePath )
    {
        return normalizeAssetID( PathUtil::joinPath( domain, domainRelativePath ) );
    }

    optional<DiskPath> AssetPaths::toDiskPath( string_view assetID ) const
    {
        const string id = normalizeAssetID( assetID );
        if ( id.empty() )
        {
            SW_LOG_ERROR_ID( "AssetPaths.WriteNotAssetID", "'%#' is not an asset id (a disk path, empty, leaving the tree with '..' or holding ':' or NUL) - nothing is written there", assetID );
            return nullopt;
        }
        // 이미 있는 파일이면 그 디스크 경로가 답이다(덮어쓸 자리). 상대 키는 읽기가 검색 순서로 고른 그 도메인의 파일이다.
        // 덮는 층(쿠킹 폴더 · 플랫폼 전용 파일)은 빼고 찾는다. 쿠킹 폴더는 읽기 전용이고, 임포트 산출물과 `.meta` 는 기본 자리에 있어야 한다.
        AbsolutePath existing = _pState->resolveLoose( id, id, false );
        if ( existing.empty() == false )
            return optional<DiskPath>{ std::move( existing ) };
        const optional<State::DomainLocation> location = _pState->mapGlobalIDToRoot( id );
        if ( location.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetPaths.WriteRelativeKeyMissing", "'%#' is a relative key with no file yet - give the domain (e.g. game/%#) to create it", assetID, id );
            return nullopt;
        }
        AbsolutePath result = location->makePath();
        // 붙인 디스크 도메인의 폴더는 대소문자가 섞일 수 있다. 대소문자를 구분하는 파일 시스템에서 소문자 키를 그대로 이으면 이미 있는 폴더 옆에 대소문자만 다른 새 폴더가 생기므로,
        // 있는 성분은 디스크 표기를 쓰고 없는 성분부터는 id 의 표기를 쓴다. 콘텐츠 트리의 도메인은 소문자 규칙이라 훑지 않고 새 성분도 소문자다(Windows 도 그대로 소문자로 잇는다).
        if constexpr ( AssetPathsInternal::kCaseSensitiveFileSystem )
        {
            const optional<State::DomainLocation> mounted = _pState->_diskDomains.find( id );
            if ( mounted.has_value() )
                result = FileUtil::makePathIgnoringCase( mounted->_root, mounted->_key );
        }
        if ( result.empty() )
        {
            SW_LOG_ERROR_ID( "AssetPaths.WriteResolvedNotAbsolute", "'%#' resolved to '%#', which is not an absolute disk path", assetID, location->_key );
            return nullopt;
        }
        return result;
    }

    bool AssetPaths::mountDiskDomain( string_view domainName, const AbsolutePath& diskFolder )
    {
        const string domain       = PathUtil::normalizePath( domainName ).str();
        const bool   bInvalidName = domain.empty() || domain.find_first_of( "/\\:" ) != string::npos || domain == "." || domain == "..";
        if ( bInvalidName )
        {
            SW_LOG_ERROR_ID( "AssetPaths.MountNameInvalid", "Cannot mount disk domain '%#' - the name is one path component without ':'", domainName );
            return false;
        }
        const AbsolutePath folder = diskFolder.empty() ? AbsolutePath{} : diskFolder.join( {} );
        if ( folder.empty() || FileUtil::isFolder( folder ) == false )
        {
            SW_LOG_ERROR_ID( "AssetPaths.MountFolderMissing", "Cannot mount disk domain '%#' - '%#' is not an existing absolute folder", domainName, diskFolder.str() );
            return false;
        }
        const AbsolutePath& root = _pState->_tables.get()._contentRootFolderPath;
        if ( root.empty() == false && PathUtil::isPathUnderRoot( root.str(), folder.str(), RootInclusion::IncludeRoot ) )
        {
            SW_LOG_ERROR_ID( "AssetPaths.MountInsideContentRoot", "Cannot mount disk domain '%#' - '%#' is inside the content root (packs-only builds would read loose assets)", domainName, diskFolder.str() );
            return false;
        }
        const optional<AbsolutePath> mountedFolder = _pState->_diskDomains.add( domain, folder );
        if ( mountedFolder.has_value() )
        {
            if ( mountedFolder->isSamePath( folder ) ) // 디스크 폴더다 — 접은 키로 견주면 리눅스에서 대소문자만 다른 폴더가 같아진다
                return true;
            SW_LOG_ERROR_ID( "AssetPaths.MountConflict", "Cannot mount disk domain '%#' at '%#' - it is already mounted at '%#'", domainName, diskFolder.str(), mountedFolder->str() );
            return false;
        }
        clearPathCache();
        return true;
    }

    bool AssetPaths::unmountDiskDomain( string_view domainName )
    {
        const string domain = PathUtil::normalizePath( domainName ).str();
        if ( _pState->_diskDomains.remove( domain ) == false )
        {
            SW_LOG_ERROR_ID( "AssetPaths.DomainNotMounted", "Cannot unmount disk domain '%#' - it is not mounted", domainName );
            return false;
        }
        clearPathCache();
        _pState->_onDiskDomainUnmounted.broadcast( domain );
        return true;
    }

    const IContentFileSource& AssetPaths::getFileSource() const
    {
        const IContentFileSource* const pSource = _pState->_fileSourceTarget.get();
        if ( pSource != nullptr )
            return *pSource;
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_WEB )
        // 웹의 팩은 가상 파일 시스템 `/Packs` 에 있어 경로로 열린다(패키징이 미리 올리고 청크는 `WebPackChunkSource` 가 쓴다).
        return _pState->_diskFileSource;
#elif defined( SW_PLATFORM_ANDROID )
        // 팩이 APK 안이라 경로로 열리지 않는다 — 호스트가 소스(AAsset)를 넘겨야 한다(`AppEntry::run`).
        FatalFormat::reportFatalError( "No content file source is bound on this platform" );
#else
    #error "Unsupported platform"
#endif
    }

    Subscription AssetPaths::setFileSource( const IContentFileSource* pSource )
    {
        return _pState->_fileSourceTarget.bind( pSource );
    }

    DiskDomainUnmountedEvent& AssetPaths::onDiskDomainUnmounted()
    {
        return _pState->_onDiskDomainUnmounted;
    }

    bool AssetPaths::isMountedDiskDomainID( string_view assetID ) const
    {
        if ( _pState->_diskDomains.empty() )
            return false;
        return assetID.empty() == false && PathUtil::isAbsolutePath( assetID ) == false &&
               _pState->_diskDomains.find( PathUtil::normalizePath( assetID ).str() ).has_value();
    }

    uint64 AssetPaths::getDiskDomainGeneration() const
    {
        return _pState->_diskDomains.getGeneration();
    }

    void AssetPaths::collectMountedDiskDomains( vector<string>& outListDomain ) const
    {
        outListDomain.clear();
        _pState->_diskDomains.collectDomains( outListDomain );
    }

    const AbsolutePath& AssetPaths::getScratchFolderPath()
    {
        // 실행 뿌리는 프로세스 동안 바뀌지 않는다(`ProcessRoots`) — 한 번 잇는다.
        static const AbsolutePath s_scratchFolderPath = ProcessRoots::get()._run.join( getDomainName( AssetDomainRole::Scratch ) );
        return s_scratchFolderPath;
    }

    const AbsolutePath& AssetPaths::getRootFolderPath() const
    {
        return _pState->_tables.get()._contentRootFolderPath; // 표는 놓지 않으므로 참조가 유효하다
    }

    bool AssetPaths::setSearchPriority( const vector<string>& listPriority )
    {
        if ( listPriority.empty() )
            return false;

        // 첫 `initialize()` 는 소유자의 기동(직렬)에서 표를 짓는다 — 성공 표시가 서기 전의 호출은 단언 대상이 아니다.
        if ( _pState->_bInitialized )
            AssetPathsInternal::assertSerialPhase( "setSearchPriority" );

        // 검색 루트는 디스크를 보고 짓는다 — 잠금 밖에서 지은 뒤 우선순위와 함께 한 표로 갈아 끼운다.
        vector<AbsolutePath> listAssetFolder = AssetPathsInternal::makeAssetFolders( _pState->_tables.get()._contentRootFolderPath, listPriority );
        _pState->_tables.publish( [&]( State::PathTables::Table& table )
        {
            table._listSearchPriority = listPriority;
            if ( table._contentRootFolderPath.empty() == false )
                table._listAssetFolder = std::move( listAssetFolder );
        } );
        clearPathCache();
        return true;
    }

    const vector<string>& AssetPaths::getSearchPriority() const
    {
        return _pState->_tables.get()._listSearchPriority;
    }

    void AssetPaths::clearPathCache()
    {
        _pState->_pathCache.clear();
    }

    void AssetPaths::setHostTarget( BuildTarget target )
    {
        AssetPathsInternal::assertSerialPhase( "setHostTarget" );
        uint32 excludedCount = 0;
#define SW_COUNT_HOST_EXCLUDED_GROUP( Target, Group ) excludedCount += target == BuildTarget::Target ? 1u : 0u;
        SW_TARGET_EXCLUDED_GROUP_TABLE( SW_COUNT_HOST_EXCLUDED_GROUP )
#undef SW_COUNT_HOST_EXCLUDED_GROUP
        const optional<BuildTarget> excludingTarget = excludedCount > 0 ? optional<BuildTarget>{ target } : nullopt;
        _pState->_tables.publish( [&excludingTarget]( State::PathTables::Table& table )
        { table._excludingHostTarget = excludingTarget; } );
        if ( excludedCount > 0 )
            SW_LOG_INFO_ID( "AssetPaths.HostTargetDoesNot", "Host target %# does not read %# asset groups", BuildTargetInfo::getName( target ), excludedCount );
    }

    void AssetPaths::setTargetPlatform( string_view platformID )
    {
        AssetPathsInternal::assertSerialPhase( "setTargetPlatform" );
        _pState->_tables.publish( [platformID]( State::PathTables::Table& table )
        { table._targetPlatformID = StringUtil::toLower( platformID ); } );
        clearPathCache();
    }

    const string& AssetPaths::getTargetPlatform() const
    {
        return _pState->_tables.get()._targetPlatformID; // 표는 놓지 않으므로 참조가 유효하다
    }

    bool AssetPaths::isExcludedForHost( string_view assetPath ) const
    {
        const optional<BuildTarget>& excludingTarget = _pState->_tables.get()._excludingHostTarget; // 표 하나를 잡아 그 안에서 읽는다
        return excludingTarget.has_value() && isExcludedForTarget( *excludingTarget, assetPath );
    }

    bool AssetPaths::isExcludedForTarget( BuildTarget target, string_view assetPath )
    {
        const string_view group = AssetTypeRegistry::findExcludeGroup( assetPath );
        if ( group.empty() )
            return false;
#define SW_MATCH_TARGET_EXCLUDED_GROUP( Target, Group )                                               \
    if ( target == BuildTarget::Target && StringUtil::equals( group, #Group, TextCase::IgnoreCase ) ) \
        return true;
        SW_TARGET_EXCLUDED_GROUP_TABLE( SW_MATCH_TARGET_EXCLUDED_GROUP )
#undef SW_MATCH_TARGET_EXCLUDED_GROUP
        return false;
    }

    vector<string> AssetPaths::collectContentDomains( const AbsolutePath& contentRoot, const vector<ContentRootType>& listType )
    {
        using Layout = AssetPathsInternal;
        vector<string> listLayer;
        for ( const Layout::DomainRow& row : Layout::kArrDomainRow )
        {
            listLayer.emplace_back( row._name );
        }
        for ( const string& name : Layout::collectDLCNames( contentRoot ) )
        {
            listLayer.push_back( PathUtil::joinPath( SW_CONTENT_DLC_DOMAIN, name ) );
        }
        vector<string> listDomain;
        for ( const string& layer : listLayer )
        {
            for ( const ContentRootType type : listType )
            {
                const string_view prefix = Layout::getTypeRow( type )._prefix;
                string            domain = prefix.empty() ? layer : PathUtil::joinPath( prefix, layer );
                if ( FileUtil::isFolder( joinContentPath( contentRoot, domain ) ) ) // 개발 전용 · 원본 폴더는 배포 체크아웃에 없을 수 있다
                    listDomain.push_back( std::move( domain ) );
            }
        }
        return listDomain;
    }

    vector<string> AssetPaths::collectProjectDomains( const AbsolutePath& contentRoot )
    {
        vector<string> listDomain = collectContentDomains( contentRoot, { ContentRootType::Authored, ContentRootType::Development } );
        VectorUtil::removeIf( listDomain, []( const string& domain )
        {
            const bool bProject = domain == constant::path::kGamePack || isUnderDomain( domain, SW_CONTENT_DLC_DOMAIN ) || findRootType( domain ) == ContentRootType::Development;
            return bProject == false;
        } );
        return listDomain;
    }

    bool AssetPaths::collectContentFiles( const AbsolutePath& contentRoot, string_view extension, vector<AbsolutePath>& outListFile )
    {
        if ( FileUtil::isFolder( contentRoot ) == false )
            return false;
        for ( const string& domain : collectContentDomains( contentRoot, { ContentRootType::Authored, ContentRootType::Development } ) )
        {
            vector<AbsolutePath> listDomainFile;
            if ( FileUtil::collectFiles( joinContentPath( contentRoot, domain ), extension, listDomainFile, ScanDepth::Recursive ) == false )
                return false;
            outListFile.insert( outListFile.end(), listDomainFile.begin(), listDomainFile.end() );
        }
        return true;
    }
} // namespace sw
