/**
 * @file PathUtil.h
 * @brief 경로 글(`/` · `\\` 구분 UTF-8)을 나누고 접고 잇는 함수입니다. 디스크를 보지 않는다. 디스크 I/O 는 `FileUtil`, 경로 값 형식은 `AbsolutePath` · `DiskPath` · `PathKey` 다.
 * @details 언리얼이 경로 글(`FPaths`)과 디스크(`IFileManager`)를 가르는 것과 같은 자리다. 한 구조체에 글 처리 · 디스크 I/O · 쓰기 정책이 섞여 있던 `FileUtil` 에서 뗐다.
 *          글로 받는 입구라 형식 경로(`AbsolutePath`)에는 그 형식의 멤버를 먼저 쓴다. 맵 키에는 `normalizePath`, 파일 열기에는 `normalizeSeparators` 를 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Path/PathKey.h"

namespace sw
{
    /** @brief 루트 포함 판정(`PathUtil::isPathUnderRoot`)이 루트 자신도 안으로 볼지입니다. */
    enum class RootInclusion : uint8
    {
        ExcludeRoot, ///< 루트 아래만 안이다
        IncludeRoot, ///< 루트 자신도 안이다
    };

    /** @brief 경로 글 함수 묶음입니다. 모두 순수 함수라 어느 스레드에서나 부른다. */
    struct SW_API PathUtil
    {
        /** @brief 전체 경로를 디렉터리와 파일 이름 뷰로 나눕니다(할당 없음). */
        static void splitPath( string_view fullPath, string_view& outFolderPath, string_view& outFileName );
        // 아래 넷(파일 이름 · 디렉터리 · 확장자 · 확장자 뗀 이름)은 받은 글의 일부를 뷰로 돌려준다(할당 없음). 소유가 필요하면 부르는 쪽이 `string{ … }` 로 만든다.
        // 언리얼 `FPathViews::GetCleanFilename` 처럼 뷰 하나로 두고, 글을 새로 만드는 `FPaths` 판은 두지 않는다. 임시 `string` 을 넘기면 그 문이 끝날 때 뷰가 끊기므로
        // 그 오버로드(`TemporaryString`)를 지운다. 임시를 쓰려면 먼저 변수에 담는다.
        template <typename T>
        using TemporaryString = std::enable_if_t<std::is_same_v<T, string>, int32>;

        /** @brief 경로의 파일 이름 부분입니다. */
        [[nodiscard]] static string_view getFileNamePart( string_view fullPath );
        template <typename T, TemporaryString<T> = 0>
        static string_view getFileNamePart( T&& temporary ) = delete;
        /** @brief 경로의 디렉터리 부분입니다. 부모가 루트면 루트를 남기고(`/a` → `/`, `C:/a` → `C:/`), 루트 자신의 부모는 빈 글입니다. */
        [[nodiscard]] static string_view getFolderPart( string_view fullPath );
        template <typename T, TemporaryString<T> = 0>
        static string_view getFolderPart( T&& temporary ) = delete;
        /** @brief 마지막 확장자(예: ".hlsl")를 점까지 포함한 부분입니다. 없으면 빈 글입니다. */
        [[nodiscard]] static string_view getExtension( string_view fileName );
        template <typename T, TemporaryString<T> = 0>
        static string_view getExtension( T&& temporary ) = delete;
        /** @brief 경로가 지정한 확장자로 끝나는지 대소문자 구분 없이 확인합니다(앞의 '.' 는 생략해도 됩니다). ".modifiers.json" 같은 두 단계 접미사도 맞춥니다. */
        static bool hasExtension( string_view fileName, string_view extension );
        /** @brief 지정한 확장자 중 하나와 대소문자 구분 없이 일치하는지 확인합니다. */
        static bool hasAnyExtension( string_view fileName, std::initializer_list<string_view> listExtension );
        /** @brief 확장자를 바꿉니다. */
        static string replaceExtension( string_view fileName, string_view extension );
        /** @brief 확장자를 뗀 앞부분입니다. */
        [[nodiscard]] static string_view removeExtension( string_view fileName );
        template <typename T, TemporaryString<T> = 0>
        static string_view removeExtension( T&& temporary ) = delete;
        /**
         * @brief @p path 가 @p root 아래(경로 구간 경계 기준)에 있으면 그 아래 부분을 `/` 구분자로(원래 철자) 돌려주고 true 입니다. 루트 자신이거나 밖이면 false 입니다.
         * @details 글로만 비교합니다(파일 시스템을 보지 않고 `..` 를 만들지 않습니다). 대소문자는 이 OS 의 규칙입니다(Windows 무시 · POSIX 구별) — 부르는 쪽이 고르던 `bIgnoreCase` 는
         *          없앴다(리눅스에서도 무시를 고르면 대소문자만 다른 바깥 폴더를 안으로 봤다). `makeRelativePath` 는 절대화한 두 경로를 구간별로 맞대어 루트 밖이면 `../` 를 만듭니다.
         */
        [[nodiscard]] static bool tryMakePathUnderRoot( string_view root, string_view path, string& outRelative );
        /**
         * @brief `/` 로 맞추고 끝 구분자를 뗀 @p key 가 @p folderKey 자신이면 빈 글, 그 아래면 `/` 뒤 글을 @p outRest 에 담고 true 입니다. 밖이면 false 입니다.
         * @details 대소문자를 가린다(묶음 · 메모리 콘텐츠 소스의 이름 규칙). 디스크 경로는 OS 규칙을 따르는 `tryMakePathUnderRoot` 를 쓴다. @p outRest 는 @p key 를 가리킨다.
         */
        [[nodiscard]] static bool tryStripFolderPrefix( string_view key, string_view folderKey, string_view& outRest );
        /**
         * @brief @p path 에 `..` 구간이 있으면 true 입니다. 포함 판정(`tryMakePathUnderRoot` · `isPathUnderRoot`)은 이런 경로를 밖으로 본다 —
         *        글 접두 비교라 `root/../x` 를 안으로 봤다(감사 C-18, 언리얼은 `FPaths::CollapseRelativeDirectories` 뒤 비교). 풀지 않고 거절한다(심볼릭 링크를 지나면 글로 푼 결과가 틀린다).
         */
        [[nodiscard]] static bool hasParentComponent( string_view path );
        /**
         * @brief @p name 이 폴더 바로 아래 한 칸의 파일 이름이면 true 입니다 — 비지 않고 `.` · `..` 가 아니며 구분자(`/` `\`) · 드라이브 표지(`:`) · NUL 이 없다.
         * @details 바깥에서 온 이름(설정 · 서버 목록 · 팩 목록 · 장부 파일 줄)을 폴더에 이어 열거나 지우기 전에 경계에서 본다. 통과하지 못한 이름은 그 폴더 밖을 가리킬 수 있다(언리얼 `FPaths::ValidatePath` 자리).
         *          쥔 폴더 기준으로 여는 `PlatformFileSystem` 의 `*Child` 연산도 이 판정 하나로 이름을 거른다.
         */
        [[nodiscard]] static bool isPlainFileName( string_view name );
        /**
         * @brief @p path 가 @p root 아래(구간 경계 기준)인지를 이 OS 의 대소문자 규칙(Windows 무시 · POSIX 구별)으로 봅니다. 루트 자신을 넣을지는 @p inclusion 이 정한다. 글 연산이라 `..` 를 풀지 않는다.
         * @details 비교 규칙은 `makeComparableDiskPath` 하나다. 맵 키용 `normalizePath` 는 POSIX 에서도 소문자로 접어 대소문자만 다른 바깥 폴더를 안으로 보므로 포함 판정에 쓰지 않는다.
         *          루트를 넣는 판과 빼는 판이 이름 둘로 갈리자 비교 규칙도 갈렸다(글 접두 / 구간). 언리얼 `FPaths::IsUnderDirectory` 처럼 입구 하나에 둔다.
         */
        [[nodiscard]] static bool isPathUnderRoot( string_view root, string_view path, RootInclusion inclusion );
        /**
         * @brief 디스크 경로를 이 OS 의 비교용 글로 만듭니다 — 구분자 `/`, 끝 구분자 없음, 대소문자는 Windows 만 소문자로 접는다.
         * @details 같은 형식끼리 `isAtOrUnderComponent` · `==` 로 견주면 포함 · 같음 판정이 OS 규칙을 따른다(감시 접두사처럼 미리 만들어 두는 자리). `normalizePath` 는
         *          에셋 id · 맵 키용(늘 소문자)이라 디스크 경로의 포함 판정에 쓰지 않는다 — 두 결과는 다른 형식이라 섞이지 않는다.
         */
        [[nodiscard]] static ComparableDiskPath makeComparableDiskPath( string_view path );
        /** @brief 경로가 절대 경로인지 확인합니다. */
        static bool isAbsolutePath( string_view path );
        /**
         * @brief 비교 · 맵 키용으로 경로를 접습니다(`\` 를 `/` 로 바꾸고 소문자로).
         * @details 결과는 `PathKey` 라 어떤 글로도 암시적으로 바뀌지 않는다 — 디스크 판정(`isPathUnderRoot` · `isSameDiskPath` …)에 그대로 넘어가지 않는다(리눅스에서 대소문자를 잃는다).
         *          키 · id 로 꺼낼 때는 `str()` · `view()` 를 적는다. Linux 의 파일 I/O 에는 쓰지 않는다(파일을 열 때는 normalizeSeparators 나 실제 파일 시스템 경로).
         */
        [[nodiscard]] static PathKey normalizePath( string_view path );
        /** @brief `normalizePath` 와 같은 접기를 @p outPath 에 씁니다(용량을 다시 쓴다). 프레임마다 많이 부르는 조회(썸네일 칸)가 키마다 할당하지 않게 둔다. */
        static void normalizePathInto( string_view path, string& outPath );
        /** @brief I/O 용으로 구분자만 정규화합니다(`\` 를 `/` 로). 대소문자는 그대로 둡니다. */
        static string normalizeSeparators( string_view path );
        /** @brief OS 고유의 경로 구분자로 바꿉니다(Windows: `\`, POSIX: `/`). */
        static string toNativeSeparators( string_view path );
        /**
         * @brief 두 디스크 경로가 같은지 이 OS 의 규칙(`makeComparableDiskPath` — 구분자 · 끝 구분자 무시, 대소문자는 Windows 만 무시)으로 봅니다.
         * @details 글로 받은 경로(설정 · 감시 사건 · 메타 글)의 한 번짜리 판정이다. 할당하지 않는다(글자마다 접어 견준다).
         *          두 쪽이 다 형식 경로면 `DiskPath::isSamePath`(정규형이라 구분자 · 끝 구분자를 보지 않는다), 반복문에서 한쪽이 고정이면 그쪽을 반복 밖에서
         *          `makeComparableDiskPath` 로 접어 아래 오버로드를 쓴다. 에셋 id 는 디스크 경로가 아니다(`isSameAssetID`). Linux 에서 대소문자 규칙이 다르다.
         */
        static bool isSameDiskPath( string_view lhs, string_view rhs );
        /** @brief 반복 밖에서 접어 둔 @p key 와 @p path 가 같은 디스크 경로인지 봅니다. @p path 만 글자마다 접는다(할당 없음). */
        static bool isSameDiskPath( const ComparableDiskPath& key, string_view path );
        /**
         * @brief 두 에셋 id(`game/maps/hub/a.scene.xml`)가 같은 id 인지 봅니다. `normalizePath` 결과의 `==` 와 같고(`\` → `/`, 모든 OS 에서 소문자) 할당하지 않는다.
         * @details 에셋 id 는 콘텐츠 규칙상 소문자이고 키(`PathKey`)도 늘 소문자로 접는다. 디스크 규칙(`isSameDiskPath`)으로 견주면 Linux 에서만 대소문자가 갈려 OS 마다 답이 달랐다.
         */
        static bool isSameAssetID( string_view lhs, string_view rhs );
        /**
         * @brief 경로 끝의 `/` · `\` 를 모두 뗍니다. 루트 `/` 와 드라이브 루트 `C:/` · `C:\` 는 남깁니다(`C:` 는 그 드라이브의 현재 폴더라 다른 경로다).
         * @details 끝 구분자 규칙은 이 하나다 — `getFolderPart` · `joinPath` 도 같은 규칙을 쓴다. 구분자는 바꾸지 않는다(필요하면 `normalizeSeparators` 를 먼저).
         */
        static string trimTrailingSlashes( string_view path );
        /**
         * @brief 글 경로(에셋 id · 설정이 적는 프로젝트 상대 경로 · 폴더 이름)를 `/` 로 이어 붙입니다.
         * @details 디스크 경로는 받지 않는다 — 절대 루트면 오류(`File.JoinDiskPath`)를 남기고 빈 글이다. 디스크 경로는 `AbsolutePath::join` 이 잇는다(`..` · 널을 거절하고 형식이 남는다).
         * @param root 글 루트(끝 슬래시와 구분자는 정규화합니다)
         * @param relative 루트 아래 상대 경로(앞 슬래시 허용, 비어 있으면 root 만)
         * @return `root` 또는 `root/relative`. root 가 비어 있거나 디스크 경로면 빈 문자열입니다.
         */
        static string joinPath( string_view root, string_view relative );
    };
} // namespace sw
