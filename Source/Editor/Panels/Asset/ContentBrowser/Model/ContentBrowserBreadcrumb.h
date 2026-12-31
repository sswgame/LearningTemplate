/**
 * @file ContentBrowserBreadcrumb.h
 * @brief 콘텐츠 브라우저 패널(`ContentBrowserPanel`)의 판단 로직입니다. 브레드크럼 조각, 폴더 트리 캐시, 탐색 이력을 담당하며, ImGui 에 의존하지 않으므로 EditorTest 가 테스트합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Job/EditorBackgroundJob.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /**
     * @struct ContentBrowserBreadcrumb
     * @brief 브레드크럼의 조각 하나입니다. 보이는 이름과 누르면 이동할 폴더를 함께 가집니다.
     * @details 브레드크럼을 문자열 하나("Favorites / Shaders / bin")로 보관하고 누를 때 다시 쪼개면, 루트가 아닌 첫 조각("Favorites")에서 절대 경로가
     *          끊겨 다음 조각이 상대 경로가 된다. 그래서 조각마다 절대 경로를 처음부터 함께 둔다.
     */
    struct ContentBrowserBreadcrumb
    {
        string       _label;        ///< 보이는 이름
        AbsolutePath _absolutePath; ///< 누르면 이동할 폴더다. 비어 있으면 누를 수 없는 그룹 이름이다("Favorites")

        // 콘텐츠 브라우저가 호출하는 순수 함수 모음입니다. 언리얼 Content Browser 의 브레드크럼에 해당합니다.
        /** @brief 즐겨찾기에서 들어간 폴더의 브레드크럼을 만듭니다. `{ "Favorites", "" }, { @p label, @p absolutePath }` 입니다. */
        static void makeFavoriteTrail( string_view label, const AbsolutePath& absolutePath, vector<ContentBrowserBreadcrumb>& outListBreadcrumb );

        /**
         * @brief 루트 아래 폴더의 브레드크럼을 만듭니다. 루트 조각과, 루트에서 @p folderAbs 까지의 폴더마다 한 조각을 둡니다.
         * @details @p folderAbs 가 루트 아래가 아니면 루트 조각 없이 그 폴더 한 조각만 둔다.
         */
        static void makeFolderTrail( string_view rootLabel, const AbsolutePath& rootAbs, const AbsolutePath& folderAbs, vector<ContentBrowserBreadcrumb>& outListBreadcrumb );

        /** @brief 현재 브레드크럼 끝에 하위 폴더 조각 하나를 추가합니다. 이름은 폴더 이름입니다. */
        static void appendChildBreadcrumb( const AbsolutePath& childAbs, vector<ContentBrowserBreadcrumb>& inoutListBreadcrumb );
    };

    /** @brief 폴더의 직속 하위 폴더 절대 경로를 디스크에서 읽어 채우는 함수 타입입니다(`EditorFolderListing::collectChildFolders`). */
    using ContentBrowserFolderScanFunction = void ( * )( const AbsolutePath& folderAbs, vector<AbsolutePath>& outListChild );

    /** @brief 폴더 트리 노드 하나가 캐시에 두는 값입니다. */
    struct ContentBrowserFolder
    {
        vector<AbsolutePath> _listChild;             ///< 정렬한 직속 하위 폴더. 아직 읽지 않았으면 비어 있다
        string               _assetID;               ///< 이 폴더의 에셋 id. 자동화 표식을 적는 패널이 처음 쓸 때 채운다(노드마다 프레임마다 다시 짓지 않는다)
        bool                 _bCurrent{ false };     ///< 마지막 `ContentBrowserFolderCache::invalidate` 뒤에 읽었다
        bool                 _bScanWaiting{ false }; ///< 읽기를 청했고 결과가 아직 오지 않았다
    };

    /** @brief 워커가 읽은 폴더 하나의 하위 폴더입니다. */
    struct ContentBrowserFolderScan
    {
        AbsolutePath         _folderAbs;
        vector<AbsolutePath> _listChild; ///< 정렬한 직속 하위 폴더
    };

    /** @brief 하위 폴더를 읽을 폴더들이고, 읽는 잡 본문의 주인입니다. */
    struct ContentBrowserFolderScanInput
    {
        vector<AbsolutePath>             _listFolder;
        ContentBrowserFolderScanFunction _pfnScan{ nullptr };

        /** @brief 워커 본문(`EditorBackgroundJob::start`): 폴더마다 하위 폴더를 읽어 정렬합니다. 종료 신호가 오르면 싣지 않는다. */
        static optional<vector<ContentBrowserFolderScan>> scan( const ContentBrowserFolderScanInput& input, const StopToken& stopToken );
    };

    /**
     * @class ContentBrowserFolderCache
     * @brief 폴더 트리가 그리는 "폴더에서 정렬된 하위 폴더로" 의 대응을 워커가 한 번 읽어 둡니다.
     * @details 트리를 그릴 때 보이는 노드마다 하위 폴더를 디스크에서 읽으면 창을 여는 프레임과 `Content/` 가 바뀐 프레임이 노드 수만큼 멈춘다(Release 첫 프레임 12.8 ~ 17 ms).
     *          그리기는 청하기만 하고(`requestFolder`), 그린 뒤 `startScans` 가 청한 폴더를 잡 하나로 내며, 다음 프레임의 `applyScans` 가 결과를 넣는다.
     *          디스크가 바뀌면(파일 감시의 변경 번호) 호출하는 쪽이 `invalidate` 한다 — 새로 읽을 때까지 지난 목록을 그대로 그려 트리가 접혔다 펴지지 않는다.
     */
    REFLECT( DevReflect )
    class ContentBrowserFolderCache
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 디스크를 읽는 함수를 받습니다. 워커에서 부른다. 테스트는 호출 횟수를 세는 함수를 넘깁니다. */
        explicit ContentBrowserFolderCache( ContentBrowserFolderScanFunction pfnScan );

        /**
         * @brief 폴더의 값(하위 폴더는 절대 경로로 정렬)을 반환하고, 읽지 않은 폴더면 읽기를 청합니다. 디스크를 읽지 않습니다. 경로의 대소문자와 구분자가 달라도 같은 폴더로 봅니다.
         * @warning 반환한 참조는 `clear` 전까지 유효합니다. 다른 폴더를 물어 테이블이 커져도 옮겨지지 않습니다. 트리를 그릴 때 재귀 중에 이 참조를 보관하기 때문입니다.
         */
        ContentBrowserFolder& requestFolder( const AbsolutePath& folderAbs );
        /** @brief 청한 폴더의 읽기를 워커에 내고 낸 폴더 수를 반환합니다. 앞 잡이 아직 돌면 다음에 낸다. 트리를 다 그린 뒤 부릅니다. */
        uint32 startScans();
        /** @brief 워커가 다 읽은 목록을 넣습니다. 트리를 그리기 전에 부릅니다. */
        void applyScans();
        /** @brief 청했거나 읽는 중인 폴더가 있으면 true 입니다. */
        bool isPending() const { return _bScanning == SW_TRUE || _listRequest.empty() == false; }
        /** @brief 읽어 둔 목록을 낡은 것으로 표시합니다. 다음에 물으면 다시 읽고, 그때까지는 지난 목록을 돌려줍니다. */
        void invalidate();
        /** @brief 읽어 둔 것을 모두 버립니다. 다음에 물으면 다시 읽습니다. */
        void clear();

    private:
        /** @brief 청한 것과 도는 잡의 결과를 버립니다. */
        void discardScans();
        /** @brief 조회 키를 `_keyScratch` 에 짓습니다. */
        void makeKey( const AbsolutePath& folderAbs );

    private:
        PROPERTY( NoSave )
        unordered_map<string, unique_ptr<ContentBrowserFolder>>                              _mapFolder;   ///< 정규화한 폴더 경로에서 폴더 값으로의 대응이다. 값을 힙에 두므로 테이블이 커져도 참조가 유효하다
        vector<AbsolutePath>                                                                 _listRequest; ///< 다음 `startScans` 가 낼 폴더
        EditorBackgroundJob<ContentBrowserFolderScanInput, vector<ContentBrowserFolderScan>> _scanJob;
        ContentBrowserFolderScanFunction                                                     _pfnScan;
        string                                                                               _keyScratch;    ///< 조회 키를 짓는 자리다. 트리가 보이는 노드마다 프레임마다 묻는다 — 용량을 다시 써 물을 때마다 글을 잡지 않는다
        uint8                                                                                _bScanning : 1; ///< 낸 잡의 결과를 아직 넣지 않았다
    };

    /**
     * @class ContentBrowserHistory
     * @brief 콘텐츠 브라우저의 뒤로 가기 · 앞으로 가기 이력입니다. 웹 브라우저와 같은 규칙입니다.
     * @details 이력 중간에서 새 폴더로 가면 앞쪽 이력을 버린다. 지금 폴더와 같은 폴더는 다시 적지 않는다.
     *          상한(`kMaxEntryCount`)을 넘으면 가장 오래된 항목부터 버린다. 상한이 없으면 폴더를 옮길 때마다 문자열이 쌓여
     *          에디터를 오래 켜 둘수록 목록이 계속 는다.
     */
    class ContentBrowserHistory
    {
    public:
        /** @brief 폴더 이동 이력의 항목 하나입니다. 돌아갈 때 브레드크럼도 그때 형태 그대로 복원합니다. */
        struct Entry
        {
            AbsolutePath                     _folderPathAbs;
            vector<ContentBrowserBreadcrumb> _listBreadcrumb;
        };

        /** @brief 기억하는 최대 폴더 수입니다. */
        static constexpr size_t kMaxEntryCount = 64;

        /** @brief 빈 이력을 만듭니다. */
        ContentBrowserHistory();

        /**
         * @brief 새로 연 폴더를 적습니다. 지금 위치 뒤의 앞으로 가기 이력은 버립니다.
         * @param folderAbs 구분자를 `/` 로 맞춘 절대 경로입니다. 지금 폴더와 같으면(대소문자 · 구분자 무시) 적지 않습니다.
         */
        void record( const AbsolutePath& folderAbs, const vector<ContentBrowserBreadcrumb>& listBreadcrumb );
        /** @brief 이전 폴더로 돌아갈 수 있으면 true 입니다. */
        bool canNavigateBack() const { return _currentIndex > 0; }
        /** @brief 다음 폴더로 나아갈 수 있으면 true 입니다. */
        bool canNavigateForward() const { return _currentIndex >= 0 && _currentIndex + 1 < static_cast<int32>( _listEntry.size() ); }
        /**
         * @brief 이전 항목으로 옮기고 그 항목을 반환합니다. 돌아갈 곳이 없으면 nullptr 이고 위치는 그대로입니다.
         * @warning 반환한 포인터는 다음 `record` 전까지만 유효합니다.
         */
        const Entry* stepBack();
        /** @brief 다음 항목으로 옮기고 그 항목을 반환합니다. 나아갈 곳이 없으면 nullptr 입니다. 유효 기간은 `stepBack` 과 같습니다. */
        const Entry* stepForward();

    private:
        vector<Entry> _listEntry;
        int32         _currentIndex;
    };
} // namespace sw::editor
