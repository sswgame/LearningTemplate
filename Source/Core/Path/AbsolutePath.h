/**
 * @file AbsolutePath.h
 * @brief 검증을 지난 절대 디스크 경로 형식 둘입니다. 읽기만 하는 `DiskPath` 와 쓸 수도 있는 파생 `AbsolutePath` 이고, 디스크 I/O(R2) · 라이브러리 로드 · 실행 파일 경로가 받는다.
 * @details `PathUtil::isAbsolutePath` 는 `C:foo`(드라이브 상대) · `\foo`(드라이브 없는 루트)도 절대로 보지만 이 형식은 그것들을 거절한다.
 *          Windows 는 `X:/` · `X:\` · UNC(`//서버/공유`), POSIX 는 `/` 로 시작해야 한다. 만드는 길은 `tryMake` 하나이고 그 자리에서 정규화한다(구분자 `/` · 중복 · 끝 구분자 · `.` · `..`, 대소문자는 그대로).
 *          에셋 id 를 푼 경로(`AssetPaths::toDiskPath` · `findLooseFile`)는 `DiskPath` 라, 콘텐츠 파일을 읽기 전용 · 밖에서 바뀜 확인 없이 바로 쓰는 코드가 컴파일되지 않는다.
 *          쓰는 자리는 문(에디터 `AssetWriter`, 엔진 쪽은 `AssetWriteKey` 의 친구) 하나를 지난다. 언리얼이 저장을 `UPackage::SavePackage` 로, 유니티가 `AssetDatabase` 로 모은 자리다.
 *          만들 때 한 번 검증한 값을 들고 다니는 형식이다(언리얼 `FPaths::IsRelative` 의 반대와는 다르다).
 *          로그 · 파일을 쓰지 않는 값 형식이라 낮은 층(`Core/Path`)에 둔다 - 프로세스(`Process::Command`) · 파일 · 모듈이 함께 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

namespace sw
{
    /**
     * @class DiskPath
     * @brief 검증을 지난 절대 경로 글입니다 — 읽기 · 있는지 묻기 · 나열이 받는다. 만드는 길은 `AbsolutePath`(글에서) 하나이고, 거꾸로 `AbsolutePath` 로 바뀌지 않는다.
     */
    class SW_API DiskPath
    {
    public:
        /** @brief 빈 경로입니다(아직 정하지 않은 값 칸). 그 값을 받은 I/O 는 실패한다. */
        DiskPath() = default;

        // 아래 넷과 `AbsolutePath` 의 넷은 돌려주는 형식만 다르고 몸통은 `make*Text` 하나다. C++17 에는 deducing this 가 없어 접으려면 CRTP 기반 층이 하나 더 들어 한 줄 전달 넷보다 비싸다.
        /** @brief `AbsolutePath::join` 과 같은 규칙입니다. */
        [[nodiscard]] DiskPath join( string_view relative ) const { return DiskPath{ makeJoinedText( relative ) }; }
        /** @brief `AbsolutePath::getParent` 와 같은 규칙입니다. */
        [[nodiscard]] DiskPath getParent() const { return DiskPath{ makeParentText() }; }
        /** @brief `AbsolutePath::appendSuffix` 와 같은 규칙입니다. */
        [[nodiscard]] DiskPath appendSuffix( string_view suffix ) const { return DiskPath{ makeTextWithSuffix( suffix ) }; }
        /** @brief `AbsolutePath::removeExtension` 과 같은 규칙입니다. */
        [[nodiscard]] DiskPath removeExtension() const { return DiskPath{ makeTextWithoutExtension() }; }

        /** @brief 경로 글입니다(구분자 `/`). */
        [[nodiscard]] const string& str() const { return _path; }
        [[nodiscard]] const utf8*   c_str() const { return _path.c_str(); }
        /** @brief `FileUtil::toDiskPath` 가 거절한 글(빈 글 · 상대 경로)에서 만든 빈 경로면 true 입니다. */
        [[nodiscard]] bool empty() const { return _path.empty(); }

        /**
         * @brief 이 OS 에서 같은 파일 · 폴더를 가리키는지 봅니다(대소문자는 Windows 만 무시). 할당하지 않는다.
         * @details 두 글이 정규형(구분자 `/`, 끝 구분자 · `.` · `..` 없음)이라 길이가 다르면 다르고, POSIX 는 바이트 비교 하나다. `operator==` 는 정렬(`operator<`)과
         *          같은 바이트 규칙이라 Windows 에서 대소문자만 다른 두 표기를 다르게 본다. 언리얼 `FPaths::IsSamePath` 자리다.
         */
        [[nodiscard]] bool isSamePath( const DiskPath& other ) const noexcept;

        [[nodiscard]] bool operator==( const DiskPath& other ) const { return _path == other._path; }
        [[nodiscard]] bool operator!=( const DiskPath& other ) const { return _path != other._path; }
        /** @brief 글의 바이트 순입니다(목록 정렬). */
        [[nodiscard]] bool operator<( const DiskPath& other ) const { return _path < other._path; }

    protected:
        explicit DiskPath( string path )
            : _path{ std::move( path ) }
        {
        }

        string makeJoinedText( string_view relative ) const;
        string makeParentText() const;
        string makeTextWithSuffix( string_view suffix ) const;
        string makeTextWithoutExtension() const;

    private:
        friend struct FileUtil; // 읽기 경로 아래를 나열한 항목

        string _path;
    };

    /**
     * @class WritablePathKey
     * @brief 읽기 경로(`DiskPath`)를 쓰는 경로로 여는 열쇠입니다(`AbsolutePath::openWritable`). 위 층의 쓰기 문(`AssetWriteKey`)이 `PassKeyAccess` 로 낸다.
     */
    class WritablePathKey : public PassKey
    {
        friend class PassKeyAccess<WritablePathKey>;
        explicit WritablePathKey() = default;
    };

    /**
     * @class AbsolutePath
     * @brief 검증을 지난, 쓸 수 있는 절대 경로 글입니다. 쓰기(`FileUtil::writeFile` · `removeFile` …)는 이 형식만, 읽기는 기반 `DiskPath` 를 받는다.
     * @details 문자열에서 만드는 길은 `tryMake` · `tryResolve`(빈 값을 돌려준다)와 `FileUtil::toDiskPath`(I/O 인자 자리 — 거절한 글은 빈 경로) 셋이다.
     *          빈 경로는 기본 생성과 `toDiskPath` 가 빈 글 · 상대 경로를 받았을 때만 생기고, 그 값을 받은 I/O 는 실패한다. 글에서 암시적으로 바뀌지 않는다(아래 static_assert).
     */
    class SW_API AbsolutePath : public DiskPath
    {
    public:
        /** @brief 빈 경로입니다(아직 정하지 않은 값 칸). 그 값을 받은 I/O 는 실패한다. */
        AbsolutePath() = default;

        /** @brief @p path 가 엄격한 절대 경로면 true 입니다(Windows: `X:/` · `X:\` · UNC, POSIX: `/`). */
        [[nodiscard]] static bool isStrictAbsolute( string_view path );
        /**
         * @brief 엄격한 절대 경로면 정규화한 값을, 아니면 빈 값을 돌려줍니다.
         * @details 구분자는 `/` 로 맞추고, 중복 · 끝 구분자와 `.` 구간은 버리고, `..` 구간은 풉니다(뿌리 위로 올라가면 빈 값). 대소문자는 그대로다.
         *          같은 파일을 가리키는 두 글이 같은 값이 된다(`==` · 포함 판정). 언리얼 `FPaths::NormalizeFilename` + `CollapseRelativeDirectories` 자리다.
         */
        [[nodiscard]] static optional<AbsolutePath> tryMake( string_view path );
        /**
         * @brief 사람이 적은 경로 @p text 를 절대 경로로 풉니다 - 절대면 그 글, 상대면 @p baseFolder 아래다(R5 - 기준은 부르는 쪽이 기동 때 정한 폴더).
         * @details 드라이브 상대(`C:foo`) · 드라이브 없는 루트(`\foo`, Windows)는 어느 쪽도 아니라 빈 값이다. 빈 글도 빈 값이다. 명령줄(`CommandLineDiskPath`) · 전역 변수 경로가 함께 쓴다.
         *          정규화는 `tryMake` 와 같다(뿌리 위로 올라가면 빈 값). 그래서 결과에는 포함 판정(`PathUtil::tryMakePathUnderRoot`)이 거절하는 `..` 가 없다.
         */
        [[nodiscard]] static optional<AbsolutePath> tryResolve( string_view text, const DiskPath& baseFolder );
        /**
         * @brief 읽기 경로 @p path 를 같은 글의 쓰는 경로로 엽니다. 열쇠는 쓰기 문만 낸다.
         * @details `DiskPath` 를 만드는 길(`tryMake` · `join` · `getParent` · `FileUtil` 의 나열)이 모두 이 형식의 정규형을 내므로 다시 검사하지 않는다.
         *          글로 꺼내 `FileUtil::toDiskPath` 로 다시 올리면 Linux 에서 이름에 든 `\` 를 구분자로 바꿔 다른 파일을 가리킨다.
         */
        [[nodiscard]] static AbsolutePath openWritable( const DiskPath& path, const WritablePathKey& /*key*/ ) { return AbsolutePath{ path.str() }; }

        /**
         * @brief 이 경로 아래 @p relative 를 이은 경로입니다(언리얼 `FPaths::Combine` · `operator/` 자리). 글로 잇고 다시 `toDiskPath` 로 올리는 왕복이 없다.
         * @details 구분자는 `/` 로 맞추고 이 경로의 끝 구분자 · @p relative 의 앞뒤 구분자 · 빈 구간 · `.` 구간은 버린다. `..` 구간은 이은 부분 안에서만 풀고,
         *          이 경로 위로 올라가면(상위 탈출) 빈 경로이고, 그 값을 받은 I/O 는 실패한다(폴백 없음). 결과는 포함 판정이 밖으로 보는 `..` 를 담지 않는다.
         *          빈 경로에 이으면 빈 경로, @p relative 가 비면 이 경로(끝 구분자를 뗀)다. 할당은 결과 하나다.
         */
        [[nodiscard]] AbsolutePath join( string_view relative ) const { return AbsolutePath{ makeJoinedText( relative ) }; }
        /** @brief 부모 폴더입니다. 끝 구분자는 무시하고, 부모가 뿌리면 뿌리(`/a` → `/`, `C:/a` → `C:/`), 뿌리 자신의 부모는 빈 경로입니다(`PathUtil::getFolderPart` 와 같은 규칙). */
        [[nodiscard]] AbsolutePath getParent() const { return AbsolutePath{ makeParentText() }; }
        /**
         * @brief 마지막 성분 끝에 @p suffix 를 붙인 경로입니다(`a/b.png` + `.meta` → `a/b.png.meta`, 곁 파일 · 기록 파일 이름).
         * @details 글로 꺼내 붙이고 `toDiskPath` 로 다시 올리는 왕복 대신 쓴다(할당은 결과 하나). @p suffix 가 구분자 · 널을 담거나 이 경로가 비었거나 끝이 구분자면(뿌리 · 폴더 표기) 빈 경로다
         *          성분을 바꾸는 일은 `join` · `getParent` 가 맡는다. 언리얼 `FPaths` 의 이름 붙이기 · `std::filesystem::path::operator+=` 와 같은 자리다.
         */
        [[nodiscard]] AbsolutePath appendSuffix( string_view suffix ) const { return AbsolutePath{ makeTextWithSuffix( suffix ) }; }
        /**
         * @brief 마지막 성분의 확장자(점 포함)를 뗀 경로입니다(`a/b.png` → `a/b`). 확장자가 없으면 이 경로 그대로, 점으로 시작하는 이름(`a/.gitignore`)은 이름 전체가 확장자라 부모(`a`)다.
         * @details `PathUtil::removeExtension` 의 형식 판이다. 확장자 바꾸기는 `removeExtension().appendSuffix( … )` 로 잇는다.
         */
        [[nodiscard]] AbsolutePath removeExtension() const { return AbsolutePath{ makeTextWithoutExtension() }; }

    private:
        friend struct FileUtil; // `toDiskPath` 가 거절한 글을 빈 경로로 만든다

        explicit AbsolutePath( string path )
            : DiskPath{ std::move( path ) }
        {
        }
    };

    // 논리 경로 글(에셋 id · `DataPath` 를 꺼낸 글)이 디스크 I/O 로 새지 않게 글에서 암시적으로 만들 수 없다.
    static_assert( std::is_convertible_v<string, AbsolutePath> == false && std::is_convertible_v<string_view, AbsolutePath> == false &&
                       std::is_convertible_v<const utf8*, AbsolutePath> == false && std::is_constructible_v<AbsolutePath, DiskPath> == false,
                   "AbsolutePath is made explicitly (tryMake · tryResolve · FileUtil::toDiskPath)" );
} // namespace sw
