/**
 * @file AssetReadTrace.h
 * @brief 범위 안에서 이 스레드가 에셋 입구(`AssetIO`)로 읽은 것을 적는 기록(`AssetReadTrace`)과, 그 기록을 지금 디스크 · 팩과 다시 대조하는 지문(`AssetReadDigest`)입니다.
 * @details 엔진 수명의 주인(입력 맵 · 오디오 창구)이 읽어 둔 정의를 게임 인스턴스가 다시 설 때 그대로 쓰려면 "그때 읽은 것이 지금도 같은가" 를 알아야 한다.
 *          읽는 쪽이 기댄 파일을 손으로 적으면 빠뜨리므로(부모 · 덮어쓰기 층 · 있을 때만 읽는 파일) 입구가 적는다. 쿠킹 기록(`CookJob`)과 같은 자리다 —
 *          저것은 디스크에 남는 출력의 입력을, 이것은 프로세스 안에 든 결과의 입력을 적는다(언리얼 DDC 키 · 유니티 `AssetDatabase` 의 의존 해시).
 *          파일 밖의 입력은 합성 문맥의 키(물은 태그 `축.값`, 덮어쓰기 층 목록)다. 기록한 뒤 그 키가 바뀌었으면 낡는다(`AssetPaths::isReadContextChanged`) — 묻지 않은 태그가 바뀐 것은 상관없다.
 *          문맥에 답하는 자리(`AssetTags::capture` 로 뜬 태그 집합의 질의 · `AssetComposition::getLayers`)가 적으므로(`recordContextRead`) 읽는 쪽이 고르지 않는다. 경로 교체는 대조가 지금 표로 다시 풀어 줄마다 드러난다.
 *          대조는 내용 해시다(`AssetIO::findContentHash` — 낱개 파일은 도장이 그대로면 열지 않는다). 파싱 · 검증은 다시 하지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/AssetID.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    enum class AssetFolderListing : uint8;

    /** @brief 기록 한 줄이 무엇을 봤는가입니다(`AssetReadDigest`). */
    ENUM()
    enum class AssetReadType : uint8
    {
        Content, ///< 통째로 읽었다 — 내용 해시가 같아야 한다
        Missing, ///< 찾았는데 없었다 — 생기면 결과가 달라진다
        Present, ///< 있는지만 봤다 — 사라지면 결과가 달라진다
        Listing, ///< 폴더를 나열했다 — 목록이 같아야 한다
    };

    /**
     * @class AssetReadDigest
     * @brief 한 번의 읽기가 기댄 것의 목록입니다. 기록(`AssetReadTrace::makeDigest`)만 만든다. 기본값은 어느 읽기와도 같지 않다(`isCurrent` 가 false).
     */
    class SW_API AssetReadDigest
    {
    public:
        AssetReadDigest();

        /**
         * @brief 적힌 것을 지금 다시 봐도 모두 같으면 true 입니다(게임 스레드).
         * @details 하나라도 다르거나, 물은 문맥 키가 그 뒤에 바뀌었거나, 되짚을 수 없는 읽기(구간 · 비동기 · 디스크 경로)가 섞였거나, 읽은 것이 하나도 없으면 false 다 —
         *          false 는 "다시 읽어라" 일 뿐이라 모르는 경우는 모두 이쪽으로 접는다. 조건이 없는 읽기(글 그대로 읽은 현지화 표)는 언어를 바꿔도 줄 대조로 족하다.
         */
        [[nodiscard]] bool isCurrent() const;
        /** @brief 적힌 읽기가 하나도 없으면 true 입니다 — 기록이 감싼 일이 이 스레드에서 아무것도 읽지 않았다(든 값을 그대로 받았다). */
        [[nodiscard]] bool empty() const { return _listEntry.empty(); }

    private:
        friend class AssetReadTrace;

        /** @brief 기록 한 줄입니다. */
        struct Entry
        {
            string        _source{};    ///< 에셋 id(나열은 폴더 id) — 읽은 쪽이 넘긴 글 그대로
            string        _extension{}; ///< 나열의 확장자 거르개(`Listing` 만)
            uint64        _hash{ 0 };   ///< 내용 해시(`Content`) · 목록 해시(`Listing`)
            AssetReadType _type{ AssetReadType::Content };
        };

        vector<Entry>    _listEntry;
        vector<string>   _listContextKey;      ///< 읽는 동안 물은 문맥 키(태그 · `kLayerListKey` · `kAllTagsKey`, 겹치지 않게)
        optional<uint64> _readContextRevision; ///< 기록을 시작할 때의 읽기 문맥 번호(`AssetPaths::getReadContextRevision`). 경로 서비스가 없는 호스트(도구)는 비었다
        uint8            _bComplete : 1;       ///< 적힌 줄만으로 대조할 수 있다(기록이 만든 지문이고 되짚을 수 없는 읽기가 없었다)
    };

    /**
     * @class AssetReadTrace
     * @brief 이 객체가 사는 동안 이 스레드의 에셋 읽기를 적습니다. 스택에만 둔다(이 스레드의 기록 사슬의 한 고리 — `CookJob` 과 같은 규칙).
     * @details 안쪽 기록의 줄은 바깥 기록에도 적힌다. 든 결과를 읽지 않고 내준 쪽은 그 결과의 지문을 `replay` 로 바깥에 다시 적는다(적지 않으면 바깥 결과가 그 파일을 모른다).
     *          워커가 읽은 것은 적히지 않는다 — 기록하는 읽기는 부른 스레드에서 끝나는 것(문서 · 카탈로그의 동기 읽기)만 감싼다.
     */
    class SW_API AssetReadTrace
    {
    public:
        AssetReadTrace();
        ~AssetReadTrace();
        AssetReadTrace( const AssetReadTrace& )            = delete;
        AssetReadTrace& operator=( const AssetReadTrace& ) = delete;
        static void*    operator new( size_t )             = delete;
        static void*    operator new[]( size_t )           = delete;

        /** @brief 지금까지 적힌 것의 지문입니다. */
        [[nodiscard]] AssetReadDigest makeDigest() const { return _digest; }

        /** @brief 이 스레드에 기록이 있으면 true 입니다(입구가 해시를 셀지 정한다). */
        [[nodiscard]] static bool isRecording();
        /** @brief 에셋 @p id 를 통째로 읽었습니다(@p contentHash 는 파일 바이트의 `ContentHash::computeBytesHash`). 기록이 없으면 아무 일도 없다 — 아래 셋도 같다. */
        static void recordContent( const AssetID& id, uint64 contentHash );
        /** @brief 에셋 @p id 가 있는지 봤습니다(못 찾은 읽기도 이것이다). */
        static void recordPresence( const AssetID& id, bool bFound );
        /** @brief 폴더 @p folderID 를 @p extension 으로 걸러 나열했습니다. */
        static void recordListing( const AssetID& folderID, string_view extension, AssetFolderListing listing, const vector<AssetID>& listID );
        /** @brief 되짚을 수 없는 읽기(구간 · 비동기 · 크기만 · 디스크 경로)가 있었습니다. 이 기록의 지문은 늘 낡은 것으로 답한다. */
        static void                  recordUntracked();
        static constexpr const utf8* kLayerListKey = "*layers"; ///< 덮어쓰기 층 목록. 태그(`축.값`)와 겹치지 않는 모양이다
        static constexpr const utf8* kAllTagsKey   = "*tags";   ///< 태그 집합 전체 — 어느 태그가 바뀌어도 낡는다
        /** @brief 합성 문맥의 @p key(태그 `축.값` · `kLayerListKey` · `kAllTagsKey`)를 물었습니다. 문맥에 답하는 자리가 부른다 — 이 기록의 지문은 그 키가 바뀌면 낡는다. */
        static void recordContextRead( string_view key );
        /** @brief 읽지 않고 내준 결과의 지문 @p digest 를 이 스레드의 기록에 다시 적습니다. */
        static void replay( const AssetReadDigest& digest );

        /** @brief 나열 결과의 해시입니다(기록과 대조가 같은 함수를 쓴다). */
        [[nodiscard]] static uint64 computeListingHash( AssetFolderListing listing, const vector<AssetID>& listID );

    private:
        /** @brief 줄 하나를 이 기록과 바깥 기록에 적습니다. 같은 것을 다르게 본 줄이 겹치면(읽는 사이 바뀌었다) 대조할 수 없는 기록이 된다. */
        void addEntry( const AssetReadDigest::Entry& entry );

    private:
        AssetReadDigest               _digest;
        unordered_map<string, uint32> _mapKeyToIndex; ///< (종류 묶음, id, 확장자) → `_digest._listEntry` 번호. 넣는 자리가 `addEntry` 하나라 어긋나지 않는다
        AssetReadTrace*               _pOuter;
    };
} // namespace sw
