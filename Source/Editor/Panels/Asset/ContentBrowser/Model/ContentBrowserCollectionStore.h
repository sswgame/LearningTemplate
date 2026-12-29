/**
 * @file ContentBrowserCollectionStore.h
 * @brief 콘텐츠 브라우저의 저장 검색과 에셋 컬렉션입니다. 줄 단위 텍스트로 읽고 쓰며 ImGui 에 의존하지 않습니다(단위 테스트가 본다).
 * @details 언리얼 콘텐츠 브라우저의 Collections(로컬 · 공유) · 유니티 Project 창의 Saved Searches 와 같은 자리다.
 *          로컬 것은 에디터 상태 폴더의 `ContentBrowserCollectionStore.txt`, 공유 것은 프로젝트의 `ContentCollections.txt`(`Config/Editor`, 커밋한다)에 둔다.
 *          줄 형식: `search<TAB>이름<TAB>종류 필터 라벨<TAB>검색 글` · `collection<TAB>이름<TAB>에셋 참조`(에셋마다 한 줄). 빈 줄은 건너뛴다.
 *          에셋 참조는 GUID(`guid:<32자>`)다. 옮겨도 이어지고, 옛 경로 줄은 읽을 때 GUID 로 풀려 다음 저장부터 GUID 로 적힌다. 언리얼 컬렉션은 경로를 들고 리다이렉터로 옮김을 따라가지만, 여기는 Godot 4 의 `uid://` 처럼 정체성을 든다.
 *          읽지 못했거나 모르는 줄(병합 충돌 표시 · 새 판의 줄)이 있는 파일은 덮지 않는다 — 읽은 것만 다시 쓰면 나머지를 잃는다.
 *          읽은 뒤 밖에서(다른 사람의 커밋 · 다른 에디터) 바뀐 파일은 바뀐 항목만 얹어 쓰고, 같은 항목을 밖에서도 고쳤으면 덮지 않고 거절한다(`saveFile`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 저장 검색 하나 — 검색 글과 종류 필터를 이름으로 다시 겁니다. */
    struct ContentBrowserSavedSearch
    {
        string _name;
        string _typeFilterLabel; ///< 종류 필터 라벨(`EditorAssetBrowserFilter::_pLabel`). 비면 All
        string _searchText;
        bool   _bShared{ false }; ///< 프로젝트와 함께 커밋하는 공유 목록이다
    };

    /**
     * @brief 에셋 컬렉션 하나 — 폴더와 상관없이 모은 에셋 목록입니다(파일을 옮기지 않는다). 목록과 색인은 `add` · `remove` 로만 함께 바뀐다.
     * @details 원소는 참조 글(`AssetIndex::makeIndexedReferenceText` — 색인에 있으면 GUID, 없으면 경로 글)이고, 보일 때 지금 에셋 id 로 푼다(`getAssetID`).
     */
    class ContentBrowserCollection
    {
    public:
        ContentBrowserCollection( string_view name, bool bShared )
            : _name{ name }
            , _listAssetReference{}
            , _uniqueAssetReference{}
            , _bShared{ bShared ? SW_TRUE : SW_FALSE }
        {
        }

        const string& getName() const { return _name; }
        bool          isShared() const { return _bShared == SW_TRUE; }
        size_t        getAssetCount() const { return _listAssetReference.size(); }
        /** @brief @p index 번째 에셋의 지금 에셋 id 입니다. 색인에 없는 GUID 는 참조 글 그대로다(빠진 에셋으로 보이고, 줄은 말없이 지우지 않는다). */
        string getAssetID( size_t index ) const;
        /** @brief 파일에 적는 참조 글 목록입니다(더한 순서). */
        const vector<string>& getAssetReferences() const { return _listAssetReference; }

        /** @brief 에셋(에셋 id 또는 GUID 참조 글)을 끝에 더합니다. 이미 있으면 false 입니다. */
        bool add( string_view assetID );
        /** @brief 에셋(에셋 id 또는 GUID 참조 글)을 뺍니다. 있었으면 true 입니다. */
        bool remove( string_view assetID );

    private:
        string                _name;
        vector<string>        _listAssetReference;   ///< 더한 순서(저장 · 표시 순서)
        unordered_set<string> _uniqueAssetReference; ///< `_listAssetReference` 와 같은 원소의 색인 — 더할 때마다 목록을 훑지 않는다(파일 읽기가 에셋 수의 제곱이었다)
        uint8                 _bShared;              ///< 프로젝트와 함께 커밋하는 공유 목록이다
    };

    /**
     * @class ContentBrowserCollectionStore
     * @brief 저장 검색 · 컬렉션 목록과 두 파일(로컬 · 공유)의 읽기 · 쓰기입니다. 이름은 범위(로컬 · 공유) 안에서 겹치지 않습니다.
     */
    REFLECT( DevReflect )
    class ContentBrowserCollectionStore
    {
    public:
        REFLECT_BODY( DevReflect );
        ContentBrowserCollectionStore();

        const vector<ContentBrowserSavedSearch>& getSavedSearches() const { return _listSavedSearch; }
        const vector<ContentBrowserCollection>&  getCollections() const { return _listCollection; }

        /** @brief 저장 검색을 더하거나(같은 범위 · 같은 이름이면 바꾼다) 고칩니다. 이름이 비면 false 입니다. */
        bool saveSearch( const ContentBrowserSavedSearch& search );
        /** @brief 빈 컬렉션을 만듭니다. 이름이 비었거나 같은 범위에 이미 있으면 false 입니다. */
        bool createCollection( string_view name, bool bShared );
        /** @brief 컬렉션을 지웁니다(에셋 파일은 그대로). 있었으면 true 입니다. */
        bool removeCollection( string_view name, bool bShared );
        /** @brief 컬렉션에 에셋 id 를 더합니다. 이미 있으면 false 입니다. */
        bool addToCollection( string_view name, bool bShared, string_view assetID );
        /** @brief 컬렉션에서 에셋 id 를 뺍니다. 있었으면 true 입니다. */
        bool removeFromCollection( string_view name, bool bShared, string_view assetID );
        /** @brief 이름 · 범위의 컬렉션입니다. 없으면 nullptr 입니다. */
        const ContentBrowserCollection* findCollection( string_view name, bool bShared ) const;

        /** @brief 두 파일을 읽습니다. 없는 파일은 빈 목록이다(처음 실행). 다 읽지 못한 파일은 오류를 남기고 그 범위의 쓰기를 막습니다(`saveFile`). */
        void loadFiles( const AbsolutePath& localFilePath, const AbsolutePath& sharedFilePath );
        /**
         * @brief 한 범위의 파일을 씁니다. 실패했거나 그 파일을 다 읽지 못했으면(덮으면 읽지 못한 내용을 잃는다) 알리고 false 입니다.
         * @details 읽은(쓴) 뒤 디스크가 바뀌었으면 디스크의 판에 이 뒤 바꾼 항목(저장 검색 · 컬렉션)만 얹어 쓴다 — 밖에서 더한 다른 항목을 지우지 않는다.
         *          바꾼 항목을 밖에서도 고쳤거나 디스크의 판을 다 읽지 못하면 쓰지 않고 오류를 남긴다(편집은 메모리에 남는다).
         */
        [[nodiscard]] bool saveFile( const AbsolutePath& filePath, bool bShared );
        /** @brief 로컬 파일 경로입니다(에디터 상태 폴더의 `kLocalFileName`). */
        static AbsolutePath getLocalFilePath();
        /** @brief 공유 파일 경로입니다(프로젝트 루트 아래 `kSharedFileName`). */
        static AbsolutePath getSharedFilePath();

        static constexpr const utf8* kLocalFileName  = "ContentBrowserCollectionStore.txt";
        static constexpr const utf8* kSharedFileName = "Config/Editor/ContentCollections.txt";

    private:
        /** @brief `findCollection` 의 고칠 수 있는 짝입니다. */
        ContentBrowserCollection* findCollectionMutable( string_view name, bool bShared );
        /** @brief 한 범위의 파일을 읽습니다. 있는데 다 읽지 못했으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadFile( const AbsolutePath& filePath, bool bShared );
        /** @brief 항목(@p type 는 `s` 저장 검색 · `c` 컬렉션) 하나를 읽은 뒤 바꿨다고 적습니다. */
        void markChanged( utf8 type, string_view name, bool bShared );
        /** @brief 항목 하나(바꾼 항목 표지 `markChanged` 의 꼴)의 줄 글입니다. 없으면 빈 글입니다. */
        string makeItemText( string_view key, bool bShared ) const;
        /** @brief 항목 하나를 @p source 의 것으로 바꿉니다(@p source 에 없으면 지운다). */
        void copyItemFrom( const ContentBrowserCollectionStore& source, string_view key, bool bShared );
        /** @brief 밖에서 바뀐 디스크 글 @p diskText 에 바꾼 항목만 얹어 이 범위를 바꿉니다. 같은 항목을 밖에서도 고쳤거나 다 읽지 못하면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool mergeOutsideChanges( string_view diskText, bool bShared );
        /** @brief 저장 검색을 지웁니다. 있었으면 true 입니다. */
        FUNCTION( TestCallable )
        bool removeSearch( string_view name, bool bShared );
        /** @brief 한 범위(@p bShared)의 목록을 줄 텍스트로 만듭니다. */
        FUNCTION( TestCallable )
        string toText( bool bShared ) const;
        /** @brief 줄 텍스트를 읽어 그 범위(@p bShared)의 목록을 바꿉니다. 다른 범위의 목록은 그대로 둡니다. 모르는 줄이 있으면 그 줄 말고는 읽고 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool fromText( string_view text, bool bShared );

    private:
        vector<ContentBrowserSavedSearch> _listSavedSearch;
        vector<ContentBrowserCollection>  _listCollection;
        string                            _localBaseline;     ///< 로컬 파일에서 읽은(쓴) 글 — 쓰기 전에 디스크와 견준다
        string                            _sharedBaseline;    ///< 공유 파일에서 읽은(쓴) 글
        set<string>                       _listLocalChanged;  ///< 읽은 뒤 바꾼 로컬 항목(`markChanged` 의 표지). 읽는 동안 줄마다 더하므로 집합이다
        set<string>                       _listSharedChanged; ///< 읽은 뒤 바꾼 공유 항목
        uint8                             _bLocalUnread  : 1; ///< 로컬 파일을 다 읽지 못했다 — 쓰지 않는다
        uint8                             _bSharedUnread : 1; ///< 공유 파일을 다 읽지 못했다 — 쓰지 않는다
        [[maybe_unused]] uint8            _reserved      : 6;
    };
} // namespace sw::editor
