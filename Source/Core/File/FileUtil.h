/**
 * @file FileUtil.h
 * @brief 디스크 I/O(존재 · 읽기 · 쓰기 · 지우기 · 순회 · 시각)와 프로세스에 묶인 경로 풀기입니다. 경로 글은 `PathUtil`, 쓰기 정책은 `FileWritePolicy`, 동적 라이브러리는 `DynamicLibrary`(Core/Module), 파일 대화상자는 `FileDialog`(편집기 빌드만).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/File/ByteRange.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/File/PathUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathKey.h"
#include "Core/Time/TimePointFwd.h"

namespace sw
{
    /**
     * @brief 파일 하나의 크기와 마지막 쓰기 시각입니다. "지난번에 본 그 파일 그대로인가" 를 파일을 열지 않고 확인할 때 씁니다.
     * @details 시각은 1601 기원 100 ns 눈금입니다(플랫폼이 같다). 같은지만 비교합니다. 초 단위로 줄여 견주면 1초 안에 일어난 편집을 놓칩니다.
     *          쓰기 시각은 시계 틱(Windows 약 16 ms) 단위로 오르므로 같은 틱 안에 같은 크기로 다시 쓴 파일은 도장이 같다. 도장으로 내용 값을 캐시하는 쪽은
     *          이 프로세스의 쓰기를 쓰기 관찰자(`FileWriteListener`)로 받고, 바깥 도구의 쓰기만 시간 창으로 거른다(`ContentHashCacheSubsystem`). "바뀌었나" 를 묻는 쪽은
     *          도장이 아니라 내용 해시(`ContentHash::computeFile`)를 비교한다.
     */
    struct FileStat
    {
        uint64 _sizeBytes{ 0 }; ///< 바이트 수
        uint64 _writeTime{ 0 }; ///< 마지막 쓰기 시각(1601 기원 100 ns 눈금 - 플랫폼이 같다. 같은지만 비교한다)

        /** @brief 크기와 시각이 모두 같은지 확인합니다. */
        bool operator==( const FileStat& other ) const { return _sizeBytes == other._sizeBytes && _writeTime == other._writeTime; }
        /** @brief 크기나 시각이 다른지 확인합니다. */
        bool operator!=( const FileStat& other ) const { return ( *this == other ) == false; }
    };

    /**
     * @brief 실패를 오류 로그로 남길지입니다(바꿔 끼우는 쓰기 `FileUtil::WriteParams` · `AtomicFileWriter::commit` 의 기본은 `Log`, 셰이더 컴파일 준비의 DDC 적중만 보는 빠른 길은 `Quiet` — 못 풀면 느린 길이 같은 까닭을 한 번 남긴다).
     * @details 결과(`Error` 의 종류)는 어느 쪽이든 같다. 같은 자리를 여러 쓰는 쪽이 다투는 것이 정상인 캐시(DDC · 에셋 훑기 캐시)만 `Quiet` 를 쓴다.
     *          교체에 진 것(`Error::Type::Conflict`)은 그 자리를 다시 볼 일이라 오류 로그를 남기면 그 실행의 테스트가 "예상하지 않은 Error" 로 진다.
     *          쓰기 게이트의 거절은 `FileWritePolicy::validateWriteAllowed` 가 늘 남긴다.
     */
    enum class FailureLog : uint8
    {
        Log,   ///< 거절(읽기 전용) · 쓰기 실패 · 교체 실패를 오류로 남긴다
        Quiet, ///< 결과만 돌려준다
    };

    /** @brief 폴더 훑기가 하위 폴더로 들어갈지입니다(유니티 `SearchOption.TopDirectoryOnly` · `AllDirectories` 자리). */
    enum class ScanDepth : uint8
    {
        TopOnly,   ///< 그 폴더의 항목만
        Recursive, ///< 하위 폴더까지
    };

    /**
     * @brief `FileUtil::collectFiles` 가 받는 확장자 거르기입니다. 글 하나(비면 모두)나 확장자 표(비면 모두)에서 바로 만들고, `{}` 도 모두입니다.
     * @details 글 하나와 표를 같은 인자로 받아 폴더 형식마다 판이 둘씩 생기지 않게 한다. 뷰만 들므로 인자로만 쓴다.
     */
    class FileExtensionFilter
    {
    public:
        constexpr FileExtensionFilter() = default;
        /** @brief 확장자 하나입니다(`.json` · `json`). 빈 글이면 모두입니다. */
        template <typename TText SW_REQUIRES( std::is_convertible_v<const TText&, string_view> )>
        constexpr FileExtensionFilter( const TText& extension ) // NOLINT(misc-explicit-constructor): 부르는 쪽이 확장자 글을 그대로 넘긴다
            : _extension{ extension }
        {
        }
        /** @brief 확장자 표입니다. 표는 종류 등록의 것을 넘긴다(글을 다시 적지 않는다). */
        template <size_t N>
        constexpr FileExtensionFilter( const string_view ( &arrExtension )[N] ) // NOLINT(misc-explicit-constructor): 부르는 쪽이 확장자 표를 그대로 넘긴다
            : _listExtension{ arrExtension }
        {
        }

        /** @brief @p path 의 확장자가 거르기에 맞으면 true 입니다. */
        [[nodiscard]] bool matches( string_view path ) const
        {
            if ( _listExtension.empty() )
                return _extension.empty() || PathUtil::hasExtension( path, _extension );
            for ( const string_view extension : _listExtension )
            {
                if ( PathUtil::hasExtension( path, extension ) )
                    return true;
            }
            return false;
        }

    private:
        string_view                         _extension;
        vector_reference<const string_view> _listExtension;
    };

    /** @brief `FileUtil::reserveUniquePath` 가 잡아 만드는 항목의 종류입니다. */
    enum class FileEntryType : uint8
    {
        File,   ///< 빈 파일
        Folder, ///< 빈 폴더
    };

    // ------------------------------------------------------------------------------
    // 2) FileUtil — 디스크 I/O 와 현재 폴더 · 실행 파일에 묶인 경로 풀기(언리얼 `IFileManager` 자리, 경로 글은 `PathUtil` — `FPaths` 자리)
    //    전부 static. 성공/실패만 있는 입구는 `expected<void>`(실패 = `ExternalFailure` · 연산 이름 · 대상 경로, 까닭 로그는 입구가 남긴다)를 돌려준다
    // ------------------------------------------------------------------------------
    /** @brief 디스크 I/O 를 하는 정적 함수 묶음입니다. */
    struct SW_API FileUtil
    {
        /**
         * @brief 디렉터리 순회가 항목마다 넘기는 값입니다.
         * @details `_path` 는 콜백 안에서만 유효합니다(순회가 버퍼 하나를 다시 씁니다). 남기려면 `string` 으로 복사하십시오.
         */
        struct FolderEntry
        {
            string_view _path;               ///< 순회 루트로 시작하는 `/` 구분 UTF-8 경로(대소문자는 디스크 그대로)
            FileStat    _fileStat{};         ///< 파일의 크기 · 쓰기 시각 — 나열이 함께 준 값이라 파일마다 `tryGetFileStat` 를 묻지 않아도 된다. 폴더 · 파일이 아닌 것은 0 이다
            bool        _bFolder{ false };   ///< 디렉터리면 true(링크는 가리키는 쪽 기준)
            bool        _bReadOnly{ false }; ///< 쓰기 권한 없는 파일이면 true(나열이 준 값 — 폴더 지우기 검사가 파일마다 다시 묻지 않는다). 폴더는 false 다

            /** @brief 항목의 디스크 경로입니다(순회가 끝난 뒤에도 들 사본). 순회 루트가 절대 경로라 늘 절대 경로다. */
            [[nodiscard]] AbsolutePath makePath() const { return AbsolutePath::tryMake( _path ).value_or( AbsolutePath{} ); }
        };

        /**
         * @brief `FileUtil::writeFile` 의 모드입니다. 기본값은 가장 흔한 쓰기(바꿔 끼우기 · `Fast` · 기본 권한)입니다.
         * @details 안전과 관련된 칸(`WriteParams::SyncMode::Durable` · `WriteParams::CreateAccess::OwnerOnly`)은 부르는 쪽이 열거 이름을 적어야 켜진다.
         *          덧붙이기 + 소유자 전용은 만드는 생성자가 없다. 덧붙이기는 임시 파일 없이 대상을 열어 쓰므로 만들 때 권한을 줄 자리가 없다.
         *          언리얼 `FFileHelper::SaveStringToFile( …, EEncodingOptions, IFileManager*, uint32 WriteFlags )` 의 `WriteFlags`(`FILEWRITE_Append` …) 자리이고,
         *          글 · 바이트는 언리얼처럼 이름(SaveStringToFile · SaveArrayToFile)이 아니라 인자 형식으로 가른다.
         */
        class WriteParams
        {
        public:
            /**
             * @brief 쓰기가 내용을 저장 장치까지 내릴지입니다(`WriteParams` 의 칸, 기본은 `Fast`).
             * @details 다시 만들 수 있는 산출물(쿠킹 · 캐시 · 에셋)은 `Fast` 다 — 파일마다 fsync 하면 쿠킹이 느려진다. 다시 만들 수 없는 사용자 데이터(세이브 · 장치 키 ·
             *          사용자 설정)는 `Durable` 이다. 언리얼 `FILEWRITE_*` 에는 없고, .NET `FileOptions.WriteThrough` · SQLite `synchronous=FULL` 과 같은 자리다.
             */
            enum class SyncMode : uint8
            {
                Fast,    ///< 이름 바꾸기까지만 — 전원이 나가면 내용이 비거나 쓰레기일 수 있다(프로세스가 죽는 것은 안전하다)
                Durable, ///< 닫기 전 fsync · 바꾼 뒤 폴더 fsync — 전원이 나가도 옛 것이거나 새 것이다
            };

            /** @brief 원자적 쓰기가 만드는 파일의 권한입니다(`WriteParams` 의 칸, 기본은 `Default`). */
            enum class CreateAccess : uint8
            {
                Default,   ///< 플랫폼 기본(POSIX 0666 & ~umask)
                OwnerOnly, ///< 만들 때부터 소유자만(POSIX 0600). 비밀 파일
            };

            /** @brief 쓰기가 대상을 통째로 바꿔 끼울지 끝에 덧붙일지입니다(`WriteParams` 의 칸, 기본은 `Replace`). */
            enum class Mode : uint8
            {
                Replace, ///< 같은 폴더의 임시 파일에 다 쓰고 원본과 바꿔 끼운다(원자적)
                Append,  ///< 끝에 덧붙인다(없으면 만든다). 원자적이지 않아 끊기면 마지막 줄이 잘릴 수 있으므로 스풀 · 기록 파일에만 쓴다
            };

            constexpr WriteParams()
                : WriteParams{ SyncMode::Fast } {} // 기본 인자(`WriteParams{}`)로 쓰여 `= default` 를 쓸 수 없다 — 칸 기본값은 `FileUtil` 이 닫힌 뒤에야 풀린다
            /** @brief 바꿔 끼우는 쓰기의 동기화 · 권한입니다. */
            constexpr explicit WriteParams( const SyncMode sync, const CreateAccess access = CreateAccess::Default )
                : _sync{ sync }, _access{ access } {}
            /** @brief 놓는 방식과 동기화입니다(권한은 기본). */
            constexpr explicit WriteParams( const Mode placement, const SyncMode sync = SyncMode::Fast )
                : _placement{ placement }, _sync{ sync } {}
            /** @brief 바꿔 끼우는 `Fast` 쓰기의 실패 로그입니다(덧붙이기는 쓰기 게이트 밖의 실패를 로그 없이 돌려준다). */
            constexpr explicit WriteParams( const FailureLog failureLog )
                : _failureLog{ failureLog } {}

            constexpr Mode         getPlacement() const { return _placement; }
            constexpr SyncMode     getSync() const { return _sync; }
            constexpr CreateAccess getAccess() const { return _access; }
            constexpr FailureLog   getFailureLog() const { return _failureLog; }

        private:
            Mode         _placement{ Mode::Replace };
            SyncMode     _sync{ SyncMode::Fast };
            CreateAccess _access{ CreateAccess::Default };
            FailureLog   _failureLog{ FailureLog::Log };
        };

        /** @brief `FileUtil::tryGetFileStat` 이 무엇을 받는지입니다. */
        enum class StatTarget : uint8
        {
            FileOnly,     ///< 일반 파일만(폴더는 false). 크기를 묻는 곳 대부분
            FileOrFolder, ///< 폴더도 받는다(폴더의 크기는 플랫폼 값이라 쓰지 않는다). 폴더의 쓰기 시각을 묻는 곳
        };

        /** @brief 디렉터리 순회 콜백입니다. false 를 돌려주면 순회를 멈춥니다. */
        using FolderEntryVisitFunction = bool ( * )( void* pContext, const FolderEntry& entry );

        static constexpr uint32 kDefaultUniquePathAttempts = 1000; ///< `reserveUniquePath` 가 번호를 붙여 보는 횟수의 기본값

        /** @brief rootDir 기준 상대 경로를 만듭니다. */
        [[nodiscard]] static bool tryMakeRelativePath( const DiskPath& rootDir, const DiskPath& path, string& outResult );

        /** @brief 비교 · 맵 키가 아니라 실제 경로를 만듭니다(링크 · `.` · `..` · 8.3 짧은 이름을 풀어서). 경로가 없으면 false 입니다. 구분자는 `/` 입니다. */
        [[nodiscard]] static optional<AbsolutePath> makeCanonicalPath( const AbsolutePath& path );
        /**
         * @brief 아직 없는 경로까지 링크를 푼 실제 경로입니다. 가장 깊이 있는 조상을 `makeCanonicalPath` 로 풀고 없는 꼬리 마디를 그 뒤에 잇는다.
         * @details 꼬리에 끊어진 링크가 있거나 있는 조상을 풀지 못하면 빈 값입니다 — 거기에 만들면 링크가 가리키는 쪽에 생긴다. 판정용 글이다. 쓰기의 가두기는
         *          연 폴더 핸들에서 실제 자리를 읽는 `FileWriteTarget` 이 한다(판정과 쓰기 사이에 링크를 바꾸는 경합이 없다).
         */
        [[nodiscard]] static optional<AbsolutePath> resolveRealPath( const AbsolutePath& path );
        /**
         * @brief @p path 가 폴더 @p folder 아래(폴더 자신은 아니다)면 true 입니다. 글 판정과, 둘을 `resolveRealPath` 로 푼 판정이 모두 참이어야 한다.
         * @details 적은 이름으로 읽어 올리는 곳이 대상을 허용한 폴더 안으로 가둘 때 쓴다(폴더 안 링크가 밖을 가리키는 경우까지, 아직 없는 대상도 있는 조상의 링크를 푼다).
         *          어느 쪽이든 풀 수 없으면 false 다. 지우기 · 쓰기의 가두기는 `FileWriteTarget::isUnder` 로 판정하고 같은 값을 쓰기 입구에 넘긴다.
         */
        [[nodiscard]] static bool isPathUnderFolder( const AbsolutePath& folder, const AbsolutePath& path );

        /**
         * @brief 문자열에서 디스크 경로(`AbsolutePath`)를 만드는 명시적 입구입니다 — 디스크 I/O(`exists` · `readTextFile` · `writeFile` …)는 이 형식만 받는다(R2).
         * @details 에셋 id · `DataPath` · `PathKey` 같은 논리 경로를 글로 꺼내 I/O 에 넘기는 자리가 눈에 보이게 한다(`string_view` 라면 무엇이든 들어간다).
         *          엄격한 절대 경로면 구분자를 `/` 로 맞춘 값이다. 상대 · `C:foo` · `\foo` 는 OS 경계와 같은 오류(`File.RelativePath`)를 남기고 빈 경로 — 그 값을 받은 I/O 는 실패한다(폴백 없음).
         *          빈 글은 오류 없이 빈 경로다(없는 파일처럼 실패한다). 글을 형식으로 올리는 입구는 이것과 `AbsolutePath::tryMake`(말없이 빈 값 — 실패를 가르는 쪽) · `tryResolve`(상대는 기준 폴더 아래) 셋이다.
         */
        [[nodiscard]] static AbsolutePath toDiskPath( string_view text );
        /**
         * @brief 대상 파일이 들어갈 상위 디렉터리가 있게 합니다(없으면 재귀적으로 만듭니다). 폴더 부분이 없는 이름이면 할 일이 없어 true 입니다.
         * @details `FileUtil` 의 쓰기는 스스로 부른다. 경로를 스스로 여는 쓰기(SQLite · stdio)와 폴더만 필요한 곳(파일 옮기기)이 쓴다.
         * @return 디렉터리가 있으면 값. 만들지 못했으면 경로와 이유를 로그로 알리고 실패(연산 · 경로)입니다.
         */
        [[nodiscard]] static expected<void> ensureParentFolderExists( const AbsolutePath& filePath );
        /**
         * @brief 디렉터리가 있게 합니다(필요하면 상위 디렉터리도).
         * @details 만들지 못하면 여기서 알린다 — 말없이 넘어가면 뒤따르는 쓰기가 "열 수 없다" 로만 실패해 어느 폴더가 왜 막혔는지 모른다.
         * @return 디렉터리가 있으면 값. 만들지 못했으면 경로와 이유를 로그로 알리고 실패(연산 · 경로)입니다.
         */
        [[nodiscard]] static expected<void> ensureFolderExists( const AbsolutePath& folderPath );
        /**
         * @brief `<basePath><extension>` 이 없으면 그것을, 있으면 `<basePath><numberSeparator>2<extension>` · `3` … 가운데 처음 빈 이름을 원자적으로 만들어 자리를 잡고 그 경로를 돌려줍니다.
         * @details @p type 가 `Folder` 면 빈 폴더를, `File` 이면 빈 파일을 만든다(파일은 부른 쪽이 나중에 내용을 덮어쓴다 — `writeFile` 의 바꿔치기).
         *          "있나 보고 만들기" 는 그 사이에 같은 이름을 고른 다른 프로세스 · 스레드와 겹친다. 여기서는 만들기가 실패한 쪽이 다음 번호로 간다.
         *          지운 이름은 바로 다시 나간다(가장 작은 빈 번호). 잡은 이름에 딸린 항목을 옆에 더 두는 쪽은 그 항목을 다 지울 때까지 잡은 항목을 남긴다.
         *          부모 폴더는 만든다. @p maxAttempt 개를 다 써도 못 잡거나 쓰기 게이트가 막으면 이유를 남기고 빈 경로입니다.
         */
        [[nodiscard]] static AbsolutePath reserveUniquePath( const AbsolutePath& basePath, string_view extension, FileEntryType type, uint32 maxAttempt = kDefaultUniquePathAttempts, string_view numberSeparator = "-" );
        /** @brief @p root 바로 아래 폴더 가운데 이름이 가장 늦은 것입니다(`isReservedNameBefore`). 폴더가 없거나 훑지 못하면 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath findLatestReservedFolder( const AbsolutePath& root );
        /** @brief 경로에 항목(파일 또는 디렉터리) 이 있는지 반환합니다. 디렉터리인지는 `isFolder` 로 묻습니다. */
        static bool exists( const DiskPath& path );
        /** @brief 경로에 디렉터리가 있는지 반환합니다. */
        static bool isFolder( const DiskPath& path );
        /**
         * @brief 경로에 일반 파일이 있는지 반환합니다(디렉터리 · 없는 경로는 false, 링크는 가리키는 쪽 기준).
         * @details 후보 경로 여럿 중 처음 있는 것을 골라 파일로 읽는 곳(설정 · 낱개 에셋 · 셰이더 include · 폰트 찾기)이 씁니다 — 같은 이름의 폴더가
         *          있으면 `exists` 는 그것을 골라 다음 후보로 넘어가지 못합니다.
         */
        static bool isRegularFile( const DiskPath& path );
        /**
         * @brief 파일이 있고 쓰기가 막혀 있으면(읽기 전용 속성 · 소유자 쓰기 권한 없음) true 입니다. 없는 파일은 false 입니다.
         * @details 버전 관리의 잠금(git LFS lockable 파일은 잠그기 전까지 읽기 전용이다)을 에디터가 보여 주는 데 씁니다.
         */
        static bool isReadOnlyFile( const DiskPath& fileName );
        /**
         * @brief 쓰기 권한을 바꿉니다. false 면 모든 쓰기 권한을 제거하고(Windows 는 읽기 전용 속성), true 면 소유자 쓰기를 더합니다. 디렉터리에도 됩니다.
         * @return 바꾸지 못했으면 경로와 이유를 로그로 알리고 실패(연산 · 경로)입니다.
         */
        [[nodiscard]] static expected<void> setWritable( const AbsolutePath& path, bool bWritable );
        /** @brief 현재 작업 디렉터리를 반환합니다. 읽지 못하면 경고를 남기고 빈 경로입니다. */
        static AbsolutePath getCurrentPath();
        /** @brief 현재 작업 디렉터리를 바꿉니다. 바꾸지 못하면 false 입니다(경고를 남긴다). 프로세스 전체에 걸리므로 시나리오 체인처럼 "처음 폴더로 되돌린다" 가 필요한 곳에서만 씁니다. */
        [[nodiscard]] static expected<void> setCurrentPath( const DiskPath& path );
        /** @brief 실행 파일의 경로를 반환합니다. */
        static AbsolutePath getExecutablePath();

        /** @brief `FileStat::_writeTime` · `setFileWriteTime` 의 눈금입니다(100 ns). 1 초가 이만큼입니다. */
        static constexpr int64 kFileTimeTicksPerSecond = 10'000'000;
        /** @brief 읽기 상한을 두지 않는다는 값입니다(`readFile` · `readOptionalTextFile` 의 기본). 크기는 연 핸들로 잰 뒤 상한과 견준다. */
        static constexpr uint64 kNoReadLimit = ~uint64{ 0 };
        /** @brief 마지막 쓰기 시각을 바꿉니다(`FileStat::_writeTime` 과 같은 눈금). 바꾸지 못했으면 경로와 이유를 알리고 false 입니다. */
        [[nodiscard]] static expected<void> setFileWriteTime( const AbsolutePath& path, int64 ticks );
        /**
         * @brief 지금 시각을 `FileStat::_writeTime` 과 같은 시계 · 눈금으로 반환합니다.
         * @details 파일 시각은 파일 시계(Windows 1601 년 기준)로 나옵니다. `system_clock` 과 기준점이 다를 수 있어 그쪽의 `now()`
         *          와 비교하면 틀립니다. "이 시각 이후 바뀐 파일" 을 고를 때는 이 함수를 쓰십시오.
         */
        static int64 getCurrentFileWriteTime();
        /** @brief 파일 시계 눈금 @p ticks(`FileStat::_writeTime` · `getCurrentFileWriteTime`)를 밀리초 파일 시각으로 내림합니다. 기원은 그대로 1601 년입니다. */
        static FileTimeMilliseconds toFileTimeMilliseconds( int64 ticks );
        /**
         * @brief 파일의 크기와 마지막 쓰기 시각을 한 번의 조회로 얻습니다(크기 · 시각을 묻는 입구는 이것 하나). 없거나 읽을 수 없거나 @p target 이 받지 않는 종류면 false 입니다.
         * @details 실패를 0 크기 · 0 시각으로 돌려주지 않는다(빈 파일과 구별된다). 시각은 같은 기계 · 같은 플랫폼 안에서만 비교합니다. 파일을 여는 것보다
         *          쌉니다(이 PC 에서 열기는 ~200 us, 이 조회는 ~75 us 입니다. 둘 다 필터 드라이버를 거칩니다). 언리얼 `IFileManager::GetStatData` 자리.
         */
        [[nodiscard]] static bool tryGetFileStat( const DiskPath& fileName, FileStat& outStat, StatTarget target = StatTarget::FileOnly );
        /**
         * @brief 이 프로세스가 파일 · 폴더를 만들었거나 바꿔 끼운 횟수입니다(`writeFile` · `copyFile` 이 성공할 때, `ensureFolderExists` 가 폴더를 만들 때마다 오릅니다).
         * @details "없는 파일" 을 기억하는 캐시(`AssetPaths`)가 이 값이 바뀌면 기억을 버립니다. 파일이 생겼는데 옛 "없음" 을 돌려주지 않게 한다. 이 값을 보는 쪽은
         *          값이 같은 동안만 "없음" 을 믿는다. 이 값은 이 클래스의 입구만 올린다. 다른 프로세스(git, 바깥 편집기, 쿠커 자식)가 만든 파일은 보이지 않으므로
         *          에디터는 파일 감시 사건이 비우고(`FileChangeWatcher`), 자식 프로세스를 기다린 쪽은 `recordExternalChanges` 를 부른다.
         */
        static uint64 getCreationEpoch();
        /**
         * @brief 이 프로세스가 파일 · 폴더를 지운 횟수입니다(`removeFile` · `tryRemoveFile` · `removeFolder` 가 지웠을 때 오릅니다).
         * @details "있는 파일" 을 기억하는 캐시(`AssetPaths`)가 이 값이 바뀌면 기억을 버립니다. 지운 파일의 옛 경로를 돌려주지 않게 한다. `getCreationEpoch` 의 짝입니다.
         */
        static uint64 getRemovalEpoch();
        /**
         * @brief 바깥 프로세스가 파일을 만들거나 지웠을 수 있음을 알립니다(두 세대를 모두 올립니다). 자식 프로세스를 기다린 뒤 그 산출물을 경로로 묻는 쪽이 부릅니다.
         * @details `Process` 는 `File` 보다 아래 층이라 스스로 알리지 못한다. 만들기 · 지우기를 따로 알리는 입구는 두지 않는다(이 클래스 입구가 스스로 올린다).
         */
        static void recordExternalChanges();
        /** @brief 파일을 복사합니다(대상이 있으면 덮어씁니다). 실패하면 로그를 남기고 false 입니다. */
        [[nodiscard]] static expected<void> copyFile( const DiskPath& source, const AbsolutePath& destination );
        /** @brief 파일을 없던 자리에만 복사합니다. 대상이 있으면 덮지 않고 진다 — 있는지 확인과 만들기가 OS 호출 하나라 확인 뒤 생긴 파일도 덮지 않는다. */
        [[nodiscard]] static expected<void> copyFileWithoutOverwrite( const DiskPath& source, const AbsolutePath& destination );
        /** @brief 파일을 삭제합니다. 없었거나 삭제했으면 true 이고, 지우지 못했으면 경로와 이유를 알리고 false 입니다. */
        [[nodiscard]] static expected<void> removeFile( const AbsolutePath& path );
        /**
         * @brief 가두기를 판정한 자리 @p target 을 그 판정 때 연 폴더 기준으로 지웁니다. 결과는 경로 판과 같다.
         * @details 부르는 쪽이 "이 폴더 안에서만 지운다" 를 `FileWriteTarget::isUnder` 로 판정한 그 값을 넘긴다 — 경로를 다시 열지 않으므로 판정 뒤 링크를 바꿔도 밖을 지우지 않는다.
         */
        [[nodiscard]] static expected<void> removeFile( const FileWriteTarget& target );
        /**
         * @brief 다 쓴 임시 파일 @p tempPath(`FileSession::beginTemp`)를 @p targetPath 와 원자적으로 바꿔 끼웁니다 — `writeFile` 의 뒤 절반(쓰기 게이트 · 읽기 전용 거절 · 재시도 · 쓰기 기록)과 같다.
         * @return 바꾸지 못하면 임시 파일을 지우고 실패(연산 · 경로)입니다. 대상은 그대로다. 어느 쪽이든 세션 기록의 그 임시를 닫는다.
         */
        [[nodiscard]] static expected<void> replaceFile( const AbsolutePath& tempPath, const AbsolutePath& targetPath );
        /**
         * @brief 파일 삭제를 시도만 합니다 — 지우지 못해도 알리지 않습니다. 없었거나 삭제했으면 true 입니다.
         * @details 실패가 예상된 정리에만 씁니다(아직 매핑된 모듈 DLL 의 그림자 사본 — 다음 시작 · 종료의 정리가 지운다). 그 밖은 `removeFile`.
         */
        [[nodiscard]] static bool tryRemoveFile( const AbsolutePath& path );
        /** @brief 디렉터리를 재귀적으로 삭제합니다. 링크(심볼릭 링크 · 정션)는 따라가지 않고 링크만 지운다. 없었거나 삭제했으면 true 입니다. */
        [[nodiscard]] static expected<void> removeFolder( const AbsolutePath& path );
        /** @brief 가두기를 판정한 자리 @p target 을 그 판정 때 연 폴더 기준으로 재귀 삭제합니다. 결과는 경로 판과 같다(`removeFile( const FileWriteTarget& )` 와 같은 짝). */
        [[nodiscard]] static expected<void> removeFolder( const FileWriteTarget& target );
        /**
         * @brief 파일이나 폴더를 @p to 로 옮깁니다(같은 볼륨이면 이름만 바꿔 곧바로 끝난다). @p to 가 이미 있으면 실패입니다.
         * @details 큰 폴더를 지울 때 먼저 버릴 자리로 옮기고 지우기는 뒤에서 하는 데 쓴다 — 옮기기는 원자적이라 반쯤 지운 폴더를 다른 쪽이 보지 않는다.
         */
        [[nodiscard]] static expected<void> renamePath( const AbsolutePath& from, const AbsolutePath& to );
        /**
         * @brief 파일 · 폴더들을 OS 휴지통으로 한 번에 옮깁니다(사용자가 복원할 수 있는 삭제). 쓰기 게이트가 거절하는 경로가 하나라도 있으면 아무것도 옮기지 않고 false 입니다.
         * @details 휴지통을 쓸 수 없는 곳(Linux 에서 홈을 모를 때)은 아무것도 건드리지 않고 false 입니다(`PlatformFileUtil::hasRecycleBin` 으로 먼저 묻는다). 일부만 옮겼어도 `getRemovalEpoch` 이 오릅니다.
         */
        [[nodiscard]] static expected<void> moveToRecycleBin( const vector<AbsolutePath>& listPath );
        /** @brief 시스템 임시 디렉터리 경로를 반환합니다. 읽지 못하면 빈 경로입니다. */
        static AbsolutePath getTempFolder();
        /**
         * @brief 바이트를 파일에 씁니다(쓰기 입구는 이것과 글 판 하나). 모드는 @p params 이고 기본은 원자적 바꿔 끼우기 · `Fast` · 기본 권한입니다.
         * @details 바꿔 끼우기(`WriteParams::Mode::Replace`)는 같은 폴더의 임시 파일에 다 쓰고 결과를 확인한 뒤 원본과 바꿔 끼운다. 실패하면(디스크 가득 · 잠김 · 도중 종료)
         *          원본은 그대로 남고 반쯤 쓴 파일이 남지 않는다. 바꿔 끼우는 바이트 쓰기는 빈 내용(0 바이트)을 실패로 본다.
         *          `WriteParams::SyncMode::Durable` 은 바꿔 끼우기 전에 내용을, 뒤에 폴더 항목을 저장 장치까지 내린다(덧붙이기는 돌아오기 전에 내용을, 새 파일이면 폴더 항목도).
         *          다시 만들 수 없는 사용자 데이터(세이브 슬롯 · 장치 키 · 사용자 설정 · 되돌리기 기록)만 켠다. 파일마다 fsync 비용(수 ms)이 든다.
         *          `WriteParams::CreateAccess::OwnerOnly` 는 임시 파일을 만들 때부터 소유자만 읽고 쓰게 연다(POSIX `open( O_CREAT | O_EXCL, 0600 )`, 비밀 파일 — 장치 키).
         *          쓴 뒤 `chmod` 로 줄이면 그 사이 다른 사용자가 파일을 열어 둘 수 있다. Windows 는 사용자 프로필 폴더의 상속 ACL 을 따른다(비밀은 DPAPI 로 이 사용자에게만 풀린다).
         *          없는 부모 폴더는 만듭니다(쓰기 입구 모두 — `AtomicFileWriter` 도). 부르는 쪽이 먼저 만들지 않는다.
         *          실패의 종류: 쓰기 게이트 · 읽기 전용 대상의 거절은 `AccessDenied`, 교체에 졌으면(다른 프로세스 · 스레드가 대상을 쥐고 있거나 막 바꿨다) `Conflict`,
         *          그 밖(디스크 가득 · 권한 · 빈 내용)은 `ExternalFailure` 다. 로그는 `FailureLog` 칸이 정한다.
         */
        [[nodiscard]] static expected<void> writeFile( const AbsolutePath& fileName, vector_reference<const uint8> bytes, WriteParams params = WriteParams{} );
        /** @brief UTF-8 글을 파일에 씁니다. 모드 · 결과는 바이트 판과 같고, 빈 글은 빈 파일(덧붙이기면 할 일 없음)로 성공입니다. */
        [[nodiscard]] static expected<void> writeFile( const AbsolutePath& fileName, string_view text, WriteParams params = WriteParams{} );
        /**
         * @brief 파일의 @p range 를 outBytes 에 담습니다(기본은 파일 전체).
         * @details 구간이 파일 끝을 넘거나(`ByteRange::tryResolveSize`) 잰 크기만큼 읽지 못하면(읽기 오류 · 읽는 도중 파일이 줄어듦) 실패입니다. 끝까지 조각으로 읽는 쪽은 파일 크기로 마지막 조각을 줄인다.
         *          구간이 맨 뒤 기본 인자인 것은 부르는 곳 대부분이 전체 읽기여서다. 구간 읽기 입구를 따로 두지 않는다(비동기 `AsyncFileIOSubsystem::read` 와 같은 판정).
         *          읽을 바이트가 @p maxBytes 를 넘으면 할당하지 않고 실패다. 다른 프로세스 · 지난 실행이 쓴 파일(크래시 묶음 등)은 상한을 준다.
         */
        [[nodiscard]] static expected<void> readFile( const DiskPath& fileName, vector<uint8>& outBytes, ByteRange range = ByteRange::whole(), uint64 maxBytes = kNoReadLimit );
        /** @brief 파일 전체를 UTF-8 텍스트로 읽습니다(UTF-8 BOM 은 자동으로 뗍니다). 잘린 읽기는 false 입니다. 없는 파일은 오류 로그를 남긴다 - 없을 수 있는 파일은 `readOptionalTextFile`. */
        [[nodiscard]] static expected<void> readTextFile( const DiskPath& fileName, string& outText );
        /**
         * @brief 없을 수 있는 파일(캐시 옆 기록 · 지난 실행의 산출물)을 UTF-8 텍스트로 읽습니다. 없으면 `Missing` 이고 로그를 남기지 않습니다. 있는데 못 읽으면 `Invalid`(로그)입니다.
         * @details "있는지 묻고 읽기" 는 둘 사이에 지워지면(다시 쓰기 전에 지우는 캐시) 오류 로그가 난다 - 읽기 한 번이 답한다(R7 확인과 실행은 같은 해석).
         *          파일이 @p maxBytes 보다 크면 할당하지 않고 `Invalid` 다.
         */
        [[nodiscard]] static ReadResult readOptionalTextFile( const DiskPath& fileName, string& outText, uint64 maxBytes = kNoReadLimit );
        // 리눅스 `/proc` · `/sys` 의 의사 파일은 크기를 알리지 않아 여기 읽기로는 빈 글 · 짧은 읽기가 된다. `Process::readKernelFile` 로 읽는다.
        /**
         * @brief 크래시 보고 파일(@p pPath)을 통째로 씁니다. 할당 · 로그 · stdio · 쓰기 문이 없습니다 - 힙이 깨진 크래시 지점(시그널 처리기 포함)에서도 부를 수 있다.
         * @details 원자적이지 않다(임시 파일이 없다). 크래시 경로 밖에서는 `writeFile` 을 쓴다.
         */
        [[nodiscard]] static bool writeCrashFile( const utf8* pPath, const void* pData, size_t size );
        /**
         * @brief 이미 쓴 파일 · 폴더 @p path 를 저장 장치까지 내립니다(파일은 내용, 폴더는 항목 — 이름 바꾸기 · 만들기 · 지우기). 없는 경로는 할 일이 없어 성공입니다.
         * @details 빠른 쓰기(`writeFile`)로 쓴 결과를 되돌리기 기록을 지우기(커밋) 전에 남기는 데 쓴다. Windows 의 폴더 항목은 NTFS 가 기록하므로 할 일이 없다(`flushFolderToStorage`).
         */
        [[nodiscard]] static expected<void> flushToStorage( const AbsolutePath& path );

        /**
         * @brief 디렉터리를 훑으며 항목마다 @p visit 를 부릅니다. 들어갈 수 없는 하위 폴더는 건너뜁니다. 예외를 던지지 않습니다.
         * @details 순회가 도중에 멈추면(폴더가 순회 중에 지워짐 등) 경고하고 거기까지로 끝납니다. 항목 경로는 버퍼 하나를 다시 써서 넘깁니다.
         *          순서는 플랫폼과 무관하다 — 폴더마다 이름의 바이트 순이고, 폴더를 만나면 그 안을 먼저 걷는다(부모가 자식보다 앞). OS 순서(NTFS 이름 순, ext4 해시 순)는 쓰지 않는다.
         * @return 디렉터리를 열지 못했거나 순회가 도중에 멈췄으면 false 입니다(콜백이 멈춘 것은 실패가 아닙니다).
         */
        [[nodiscard]] static bool forEachFolderEntry( const DiskPath& folder, ScanDepth depth, FolderEntryVisitFunction visit, void* pContext );
        /** @brief 람다 · 함수 객체를 받는 판입니다. 할당하지 않습니다(함수 객체의 주소를 문맥으로 넘긴다). `func` 는 `bool( const FolderEntry& )` 입니다. */
        template <typename Func>
        [[nodiscard]] static bool forEachFolderEntry( const DiskPath& folder, ScanDepth depth, Func&& func )
        {
            using FuncType = std::remove_reference_t<Func>;
            return forEachFolderEntry( folder, depth, []( void* pContext, const FolderEntry& entry ) -> bool
            { return ( *static_cast<FuncType*>( pContext ) )( entry ); },
                                       const_cast<void*>( static_cast<const void*>( std::addressof( func ) ) ) );
        }
        /**
         * @brief 소문자 키(`normalizePath` 한 상대 경로)의 실제 디스크 표기를 찾습니다.
         * @details 에셋 id 는 소문자인데 디스크 폴더는 대소문자가 섞일 수 있다(테스트 임시 폴더, 붙인 디스크 도메인). 대소문자를 구분하는 파일 시스템에서는
         *          소문자 키를 그대로 이으면 "파일 없음" 이라 성분마다 폴더를 훑어 소문자가 같은 항목을 고른다. 이름만 대소문자가 다른 항목이 여럿이면
         *          정렬 순으로 앞선 것이다(훑는 순서에 기대지 않는다).
         * @param root 실제 표기의 절대 폴더
         * @param lowerRelative 소문자 · `/` 구분 상대 키(`..` 없음)
         * @return `root` 로 시작하는 `/` 구분 경로, 못 찾으면 빈 경로
         */
        [[nodiscard]] static AbsolutePath findPathIgnoringCase( const AbsolutePath& root, string_view lowerRelative );
        /**
         * @brief 쓰기용입니다. @p relative 를 @p root 아래의 경로로 잇되, 이미 디스크에 있는 성분은 그 표기를 쓰고 없는 성분부터는 @p relative 의 표기를 그대로 씁니다.
         * @details 대소문자를 구분하는 파일 시스템에서 소문자 id 를 그대로 이으면 대소문자만 다른 새 폴더가 생긴다(`Automation` 이 있는데 `automation` 을 만든다).
         *          `findPathIgnoringCase` 는 읽기용이라 다 있어야 답하고, 이 함수는 있는 데까지 풀고 나머지를 이어 새 파일 자리를 돌려준다. 이름만 대소문자가 다른 항목이 여럿이면
         *          정렬 순으로 앞선 것이다. 없는 성분 아래는 훑지 않는다.
         * @param root 실제 표기의 절대 폴더
         * @param relative `/` 또는 `\` 구분 상대 경로(대소문자 무관, `..` 없음)
         * @return `root` 로 시작하는 `/` 구분 경로. 성분이 모두 없어도 `root` 아래에 이어 붙인 경로다.
         */
        [[nodiscard]] static AbsolutePath makePathIgnoringCase( const AbsolutePath& root, string_view relative );
        /**
         * @brief 디렉터리에서 @p filter 에 맞는 파일을 모읍니다(열거하면서 거른다 — 모두 모은 뒤 거르면 맞지 않는 파일의 경로까지 만든다).
         * @details 실제 파일 시스템을 훑어 얻은 경로라 대소문자를 그대로 돌려줍니다(구분자만 `/` 로 바꿉니다). 그대로 열 수
         *          있는 경로여야 하기 때문입니다. 대소문자를 구분하는 파일 시스템에서는 소문자로 바꾼 경로가 곧 "파일 없음" 입니다.
         *          맵 키가 필요하면 받는 쪽에서 normalizePath 하십시오. 순서는 `forEachFolderEntry` 와 같다(폴더마다 이름의 바이트 순, 폴더를 만나면 그 안을 먼저).
         * @return 폴더가 없으면 알리지 않고 false(없으면 빈 목록이 맞는지는 부른 쪽이 정한다 — 맞으면 `(void)` 와 이유), 순회가 도중에 멈췄으면 경로를 알리고
         *         false(목록은 모은 데까지 — 부분 목록을 전부로 믿으면 지울 것 · 구울 것을 빠뜨린다)입니다.
         * @param stopToken 협조 중단 신호입니다(`StopSource::getToken`). 올라가면 알리지 않고 멈추고 false 를 돌려줍니다 — 부른 쪽이 신호를 다시 읽고 목록을 버린다. 기본값(묶이지 않은 토큰)이면 끝까지 훑는다.
         */
        [[nodiscard]] static bool collectFiles( const AbsolutePath& folder, const FileExtensionFilter& filter, vector<AbsolutePath>& outListFilePath, ScanDepth depth, const StopToken& stopToken = {} );
        /** @brief 읽기 경로 아래의 파일은 읽기 경로입니다(쓰는 경로로 바뀌지 않는다). */
        [[nodiscard]] static bool collectFiles( const DiskPath& folder, const FileExtensionFilter& filter, vector<DiskPath>& outListFilePath, ScanDepth depth, const StopToken& stopToken = {} );
        /** @brief 디렉터리 아래의 폴더를 모읍니다(경로 규칙 · 반환은 collectFiles 와 같습니다). */
        [[nodiscard]] static bool collectFolders( const AbsolutePath& folder, vector<AbsolutePath>& outListFolder, ScanDepth depth );

    private:
        friend struct FileUtilTestAccess; ///< 테스트만 비공개 멤버를 본다

        template <typename PathType>
        [[nodiscard]] static bool collectFilesInto( const DiskPath& folder, const FileExtensionFilter& filter, vector<PathType>& outListFilePath, ScanDepth depth, const StopToken& stopToken );
        template <typename PathType>
        [[nodiscard]] static bool collectFoldersInto( const DiskPath& folder, vector<PathType>& outListFolder, ScanDepth depth );

        /**
         * @brief `reserveUniquePath` 가 지은 두 이름의 차례입니다. @p left 가 앞이면 true 입니다.
         * @details 숫자 묶음은 수로, 나머지는 글자로 견준다(자연 순서) — 꼬리 번호 `-10` 이 `-9` 뒤이고, 꼬리 없는 이름이 `-2` 앞이다. 0 을 채운 시각 줄기(`yyyyMMdd-HHmmss`)는 글자 순과 같다.
         */
        [[nodiscard]] static bool isReservedNameBefore( string_view left, string_view right );
    };

    /**
     * @class AtomicFileWriter
     * @brief 큰 파일을 조각으로 이어 쓰고 끝에 원자적으로 바꿔 끼우는 쓰기입니다(`FileUtil::writeFile` 의 스트림 꼴 — 같은 임시 파일 규칙 · 쓰기 게이트 · 바꿔 끼우기).
     * @details 내용을 한 벡터로 들지 않고 쓰는 쪽(팩 스트림 쓰기)이 쓴다. 이미 쓴 자리를 덮는 `writeAt` 은 머리를 끝에 채우는 형식(헤더의 오프셋 표)의 자리다.
     *          `commit` 전에 소멸하거나 쓰기가 한 번이라도 실패하면 임시 파일을 지우고 원본은 그대로다. 언리얼 `IFileManager::CreateFileWriter` + 임시 이름 바꾸기 자리.
     */
    class SW_API AtomicFileWriter
    {
    public:
        AtomicFileWriter();
        ~AtomicFileWriter();
        AtomicFileWriter( const AtomicFileWriter& )            = delete;
        AtomicFileWriter& operator=( const AtomicFileWriter& ) = delete;

        /** @brief @p filePath 옆의 임시 파일을 엽니다. 이미 열려 있거나 쓸 수 없는 대상이면 오류입니다. */
        [[nodiscard]] expected<void> open( const AbsolutePath& filePath );
        /** @brief 끝에 @p size 바이트를 덧붙입니다. */
        [[nodiscard]] expected<void> append( const uint8* pData, size_t size );
        /**
         * @brief 끝에 0 @p size 바이트를 덧붙입니다 — 쓰지 않고 건너뛰어 성긴 파일의 구멍으로 둔다(`PlatformFileUtil::markSparse`). 큰 빈 구역(슬롯 배치의 앞 빌드 자리 · 2 GiB 넘는 테스트 팩)의 자리다.
         */
        [[nodiscard]] expected<void> appendZeros( uint64 size );
        /** @brief 이미 쓴 구간 [@p offset, @p offset + @p size) 를 덮습니다. 쓴 끝을 넘으면 오류입니다. 다음 `append` 는 다시 끝에 붙는다. */
        [[nodiscard]] expected<void> writeAt( uint64 offset, const uint8* pData, size_t size );
        /** @brief 지금까지 쓴 바이트 수입니다(다음 `append` 의 오프셋). */
        uint64 getSize() const { return _size; }
        /**
         * @brief 닫고 원본과 바꿔 끼웁니다. 실패하면 임시 파일을 지우고 오류입니다. 어느 쪽이든 이 쓰기는 닫힌다.
         * @details 실패의 종류와 @p failureLog 의 뜻은 `FileUtil::writeFile` 과 같다(교체에 졌으면 `Conflict`).
         */
        [[nodiscard]] expected<void> commit( FailureLog failureLog = FailureLog::Log );

    private:
        friend struct AtomicFileWriterTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 열린 임시 파일을 닫고 지웁니다(실패 · 소멸의 정리). */
        void discard();

    private:
        FILE*                     _pFile;
        optional<FileWriteTarget> _target; ///< 판정 때 연 대상 폴더 — 임시 만들기 · 바꿔 끼우기 · 지우기가 이 핸들 기준이다
        AbsolutePath              _tempPath;
        uint64                    _size;
    };
} // namespace sw
