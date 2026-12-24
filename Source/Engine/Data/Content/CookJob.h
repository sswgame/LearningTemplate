/**
 * @file CookJob.h
 * @brief 쿠킹 작업 하나(씬 하나, 프리팹 하나, 팩 하나)의 범위입니다. 범위 안의 모든 에셋 읽기가 그 작업의 입력으로 기록됩니다.
 * @details 쿠커는 의존 목록을 따로 적지 않는다 — 씬이 프리팹을 읽고 프리팹이 머티리얼을 읽으면 그 읽기가 모두 씬 작업의 입력이 된다(`AssetIO` 가 기록).
 *          빠뜨릴 수 있는 손 목록이 없으므로 "의존을 잊은 낡은 결과" 가 형식으로 생기지 않는다(유니티 Asset Database v2 의 동적 의존과 같은 방식).
 *          - 범위는 스레드 지역 값이다. 병렬 쿠킹에서도 읽기가 다른 작업에 섞이지 않는다. 안쪽 범위의 입력은 바깥 범위에도 기록된다.
 *            그래서 쿠킹 중의 에셋 로드는 워커로 넘기지 않고 요청한 스레드에서 읽는다(`needsCallingThreadRead` — `AssetLoadOperation::startLoad` 가 본다).
 *          - 쿠킹 세션(`CookSession`)이 열려 있는 동안 범위 밖에서 일어난 읽기는 오류다(읽기가 실패한다). 전역 캐시가 미리 읽어 둔 것을 쓰면 기록이 빠지기 때문이다.
 *          - 작업 키 = 해시(쿠커 이름, 쿠커 코드 지문, 대상, 설정 해시, 출력 이름, 정렬한 입력 목록)이다(`computeKey`). 코드 지문은 빌드가 쿠커 소스를 해시한 값이다(`CookCodeDigest`).
 *          - 입력은 셋이다(`CookInputKind`): 에셋(에셋 id 의 내용 해시), 디스크 파일(콘텐츠 루트 밖 절대 경로의 내용 해시), 목록(폴더 아래 확장자가 같은 파일 이름들의 해시, `collectFiles`).
 *            없는 것을 찾은 것도 해시 없음으로 남는다. 종류는 기록할 때 정하고 다시 풀 때 그 종류의 규칙으로만 푼다(글 모양으로 종류를 짐작하지 않는다).
 *            폴더를 훑어 정한 출력(레지스트리)은 파일이 하나 더 생겨도 읽은 파일이 바뀌지 않으므로 목록이 입력이어야 한다.
 *          - 디스크 읽기가 콘텐츠 루트 · 붙인 도메인 아래면 에셋 입력으로 기록한다(`AssetPaths::toAssetID`). 같은 파일을 절대 경로와 id 로 읽어도 입력 하나다.
 *            루트 밖으로 나가는 에셋 id(`..`)는 입력이 될 수 없어 그 읽기가 실패한다.
 *          - 에셋 읽기(`AssetID`)와 디스크 읽기(경로 글)는 입구가 다르다. 디스크 경로는 작업 폴더 기준이어도 절대 경로로 바꿔 기록한다 — 상대 글을 그대로 두면
 *            다시 풀 때(`CookInput::computeCurrentHash`) 에셋 id 로 읽혀 다른 파일이나 없음이 되고, 기록이 늘 낡거나 엉뚱한 파일과 비교된다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Content/CookCodeDigest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetPaths;
    class ByteReader;
    class ByteWriter;

    /** @brief 쿠킹 출력 하나를 베이크 · 쓰는 함수(쿠커의 `cookFile` 함수 · 씬 곁 출력 쓰기)가 알리는 결과입니다. */
    ENUM()
    enum class CookOutputResult : uint8
    {
        Written, ///< 출력 파일을 썼다
        Skipped, ///< 이 출력은 만들지 않는다(쿠킹 대상이 아니거나 바꿀 것이 없다). 기록을 남기지 않는다
        Failed,  ///< 베이크하지 못했다(이유는 함수가 오류로 남긴다)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 쿠킹 기록 · 작업 키의 형식입니다. 기록 줄 모양이나 키 기준 글을 바꾸면 판(`_version`) 하나를 올린다(언리얼 DDC 의 형식 버전 GUID 자리).
     * @details 작업 키 기준 글(`CookJob::makeKeyDescription`)과 기록 머리 줄(`CookRecord`)에는 판만 든다. 표 'SWCK' 는 글에 적지 않고, 판을 다른 저장 형식과 같은 `FormatDesc` 선언에 두려고 붙인 이름이다.
     *          판이 다른 기록 · DDC 항목은 경고 없이 미스가 되어 다시 굽는다. 판이 같은데 읽지 못하는 기록만 깨진 것으로 경고한다.
     */
    inline constexpr FormatDesc kCookFormat{ "SWCK" };

    /** @brief 입력의 종류입니다. 작업 키 · 쿠킹 기록에는 열거자 이름(`getEnumName`)을 적는다. */
    ENUM()
    enum class CookInputKind : uint8
    {
        Asset,    ///< 에셋 하나의 내용(`_source` 는 에셋 id - 다시 풀 때 검색 순서로 이긴 파일). 없으면 해시 없음
        DiskFile, ///< 콘텐츠 루트 밖 디스크 파일 하나의 내용(`_source` 는 절대 경로). 없으면 해시 없음
        Listing,  ///< 폴더(`_source`, 절대 경로) 아래(하위 폴더 포함) 확장자(`_extension`)가 같은 파일의 상대 경로 목록. 폴더가 없으면 해시 없음
        Count     // 이진 기록 읽기(`CookInput::read`)의 범위 검사 끝
    };

    /** @struct CookInput @brief 작업이 읽은 입력 하나(종류 · 출처와 그때의 내용 해시)입니다. */
    struct CookInput
    {
        CookInputKind    _kind{ CookInputKind::Asset };
        string           _source;      ///< 에셋 id(`Asset`) 또는 절대 경로(`DiskFile` · `Listing`) - 종류가 정한다
        string           _extension;   ///< 목록일 때만 쓴다(예: ".material")
        optional<uint64> _contentHash; ///< 그때의 내용 해시. 없음은 찾지 못한 입력이다(그 입력이 생기면 다시 굽는다) — 해시 0 은 값이라 표지로 쓰지 않는다

        bool operator==( const CookInput& other ) const
        {
            return _kind == other._kind && _contentHash == other._contentHash && _source == other._source && _extension == other._extension;
        }
        /** @brief 같은 입력(종류 · id · 확장자, 해시는 보지 않는다)의 동치를 문자열 하나로 만든 키입니다(탭으로 구분 — id 에는 탭이 없다). 해시 집합의 키로 쓴다. */
        string makeSourceKey() const
        {
            string key;
            key.reserve( _source.size() + _extension.size() + 3 );
            key.push_back( _kind == CookInputKind::Listing ? 'L' : ( _kind == CookInputKind::DiskFile ? 'D' : 'R' ) );
            key.push_back( '\t' );
            key.append( _source );
            key.push_back( '\t' );
            key.append( _extension );
            return key;
        }
        /**
         * @brief 이 입력의 지금 해시입니다. 에셋 · 디스크 파일은 내용 해시, 목록은 지금 목록의 해시이고, 찾지 못하면 없음입니다. 종류의 규칙으로만 푼다. 기록이 새것인지 이 값으로 본다.
         * @return 있는데 읽지 못하면(잠금 · 권한 · 도중에 멈춘 폴더 순회) 오류입니다 — 없음으로 접으면 "없던 입력" 기록과 같아져 낡은 결과를 새것으로 본다. 부르는 쪽은 오류를 "바뀌었다" 로 다룬다.
         */
        [[nodiscard]] SW_API expected<optional<uint64>> computeCurrentHash() const;
        /** @brief 지금 해시 @p currentHash(`computeCurrentHash` 의 값이나 그 캐시)가 기록과 다르면 true 입니다. 읽지 못한 입력(오류)은 바뀐 것으로 본다. */
        bool isChangedFrom( const expected<optional<uint64>>& currentHash ) const { return currentHash.has_value() == false || *currentHash != _contentHash; }

        /** @brief 이진 기록(셰이더 소스 기록) 한 줄의 최소 바이트입니다(종류 1 + 글 길이 둘 8 + 해시 있음 1 + 해시 8). */
        static constexpr size_t kMinBinaryBytes = 18;
        /** @brief 이진 기록 한 줄을 씁니다. 찾지 못한 입력은 해시가 없다 — 해시 0 은 값이라 있음 바이트를 따로 적는다. */
        SW_API void write( ByteWriter& writer ) const;
        /** @brief `write` 가 쓴 한 줄을 읽습니다. 모르는 종류 · 깨진 값이면 false 입니다. */
        [[nodiscard]] SW_API bool read( ByteReader& reader );
    };
} // namespace sw

namespace sw
{
    /**
     * @class CookJobDesc
     * @brief 작업 키에 들어가는 쿠커 쪽 값입니다.
     * @details `_output` 은 같은 입력에서 만드는 출력을 가른다 — 문화권마다의 번역 표 · 클립마다의 정점 애니메이션은 입력이 똑같아, 이 칸이 없으면 한 DDC 열쇠에 서로 다른 바이트를
     *          번갈아 썼다. `CookCache` 가 출력마다 채운다(`forOutput`). 요청 하나가 출력 하나이고 설정 해시가 그 요청인 작업(셰이더)은 비운다.
     *          쿠커와 코드 지문은 만드는 함수(`make` · `makeShader`)만 채운다. 둘을 따로 고치면 이름과 지문이 어긋나고, 빈 값은 지문 0 의 키가 된다.
     */
    class CookJobDesc
    {
    public:
        string _target;       ///< 대상 플랫폼 · 백엔드(예: "Windows")
        uint64 _settingsHash; ///< 쿠킹 설정의 해시(설정이 없으면 0 을 명시한다)
        string _output;       ///< 이 작업이 만드는 출력의 이름(`CookCache` 가 채운다)

    private:
        CookJobDesc( CookerID cooker, uint64 codeDigest, string_view target, uint64 settingsHash )
            : _target{ target }
            , _settingsHash{ settingsHash }
            , _output{}
            , _cooker{ cooker }
            , _codeDigest{ codeDigest }
        {
        }

    public:
        /**
         * @brief 쿠커 @p cooker 의 작업 값입니다. 코드 지문은 입력 목록(`Config/Build/CookCodeInputs.json`)에서 찾고, 목록에 없거나 셰이더면 계약 위반으로 멈춘다.
         * @param settingsHash 쿠킹 설정의 해시입니다. 설정이 없는 쿠커도 0 을 적어 넘긴다.
         * @param target 대상 플랫폼 · 백엔드입니다. 대상을 가리지 않는 쿠커는 `"Any"` 이고, 팩은 빌드 대상과 셰이더 폴더다.
         */
        SW_API static CookJobDesc make( CookerID cooker, uint64 settingsHash, string_view target = "Any" );
        /**
         * @brief 셰이더 컴파일 작업의 값입니다. 코드 지문이 입력 목록의 한 줄이 아니라 도구 지문(`ShaderCompiler::getToolchainDigest`, DXC 판과 경고 목록을 섞는다)이라 따로 받는다.
         * @details 지문 0 은 계약 위반으로 멈춘다.
         */
        SW_API static CookJobDesc makeShader( uint64 toolchainDigest, string_view target, uint64 settingsHash );

        /** @brief 출력 @p output 을 만드는 작업의 값입니다. */
        [[nodiscard]] CookJobDesc forOutput( string_view output ) const
        {
            CookJobDesc desc = *this;
            desc._output     = string( output );
            return desc;
        }

        CookerID getCooker() const { return _cooker; }
        /** @brief 쿠커 코드의 지문입니다 — 코드가 바뀌면 그 쿠커의 결과가 모두 다시 베이크된다. 0 이 아니다. */
        uint64 getCodeDigest() const { return _codeDigest; }

    private:
        CookerID _cooker;
        uint64   _codeDigest;
    };
} // namespace sw

namespace sw
{
    /**
     * @class CookSession
     * @brief 쿠킹 세션입니다. 살아 있는 동안 작업 범위(`CookJob`) 밖의 에셋 읽기가 오류가 되고, 쿠킹 폴더가 콘텐츠 루트 위에 읽기 전용으로 덮입니다. 쿠킹 진입점(`--cook-scenes` 등)이 하나 둡니다.
     */
    class SW_API CookSession
    {
    public:
        /**
         * @param assetPaths 세션을 여는 에셋 경로 상태(엔진 범위, `AssetPaths::openCookSession`)입니다. 세션보다 오래 산다.
         * @param cookedFolder 이 쿠킹이 쓰는 쿠킹 폴더(`-cooked-dir`)입니다. 쿠킹본이 가리키는 산출물을 검증 짓기가 이 폴더에서 읽는다.
         */
        CookSession( AssetPaths& assetPaths, const AbsolutePath& cookedFolder );
        ~CookSession();
        CookSession( const CookSession& )            = delete;
        CookSession& operator=( const CookSession& ) = delete;

        /** @brief 세션이 열렸으면 true 입니다. 열지 못했으면(까닭은 오류로 남았다) 쿠킹을 시작하지 않는다. */
        [[nodiscard]] bool isOpen() const { return _bOpen == SW_TRUE; }

    private:
        AssetPaths& _assetPaths;
        uint8       _bOpen : 1;
    };
} // namespace sw

namespace sw
{
    /**
     * @class CookJob
     * @brief 파일 머리말 참고. 스택에 만들고 범위가 끝나면 사라집니다.
     * @details 이 스레드의 작업 사슬(`findCurrent` · `_pOuter`)의 한 고리라 만든 스레드에서 만든 순서의 거꾸로 사라져야 한다. 힙에 두면 다른 스레드 · 다른 순서로
     *          소멸해 사슬이 죽은 객체를 가리키므로 `new` 를 막고, 소멸자는 자기가 사슬의 맨 안쪽이 아니면 계약 위반으로 멈춘다.
     */
    class SW_API CookJob
    {
    public:
        explicit CookJob( const CookJobDesc& desc );
        ~CookJob();
        CookJob( const CookJob& )                = delete;
        CookJob&     operator=( const CookJob& ) = delete;
        static void* operator new( size_t )      = delete;
        static void* operator new[]( size_t )    = delete;

        /** @brief 이 스레드의 가장 안쪽 작업입니다. 없으면 nullptr 입니다. */
        static CookJob* findCurrent();

        /**
         * @brief 에셋 읽기 하나를 받아들입니다(`AssetIO` 가 읽은 바이트와 함께 부른다).
         * @return 이 스레드에 작업이 있으면 입력으로 기록하고 true, 작업이 없고 세션도 없으면 true, 세션 안인데 작업 밖이면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool recordReadInput( const AssetID& id, const uint8* pData, size_t size );
        /**
         * @brief 디스크 경로 읽기 하나를 받아들입니다(`AssetIO::readTextFile` · `readBinaryFile`). 규칙은 `recordReadInput` 와 같고,
         *        절대 경로를 만들지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool recordDiskReadInput( const DiskPath& diskPath, const uint8* pData, size_t size );
        /**
         * @brief 에셋을 요청한 스레드에서 읽어야 하면 true 입니다. 이 스레드에 작업이 있거나 쿠킹 세션이 열려 있을 때입니다.
         * @details 작업 범위는 스레드 지역 값이라 워커에서 읽으면 그 읽기가 입력에서 빠진다. 에셋 로드(`AssetLoadOperation::startLoad`)는 이때 `Async` 요청도
         *          요청한 자리에서 읽는다 — 쿠킹 중 씬을 세우면 컴포넌트가 비동기로 요청하는 메시 · 텍스처 · 프리팹이 모두 그 작업의 입력이 된다.
         */
        static bool needsCallingThreadRead();
        /**
         * @brief 요청한 스레드에서 읽어야 하면(`needsCallingThreadRead`) 비동기 읽기를 거절합니다(완료가 다른 스레드에서 와서 기록이 빠진다). 쿠커는 동기로 읽는다.
         * @return 거절했으면 false 입니다(오류를 남긴다).
         */
        [[nodiscard]] static bool allowAsyncRead( const AssetID& id );
        /**
         * @brief 찾지 못한 에셋 읽기를 받아들입니다. 이 스레드에 작업이 있으면 해시 없음으로 기록합니다.
         * @details 없는 파일을 찾은 결과로 출력이 정해질 수 있다 — 그 파일이 생기면 다시 베이크해야 한다.
         */
        static void recordMissingRead( const AssetID& id );
        /** @brief 찾지 못한 디스크 경로 읽기를 받아들입니다(`recordMissingRead` 와 같고, 경로는 `recordDiskReadInput` 처럼 절대 경로로 기록한다). */
        static void recordMissingDiskRead( const DiskPath& diskPath );

        /**
         * @brief @p folderPath 아래(하위 폴더 포함) @p extension 으로 끝나는 파일을 경로 순서로 모읍니다. 이 스레드에 작업이 있으면 그 목록을 입력으로 기록합니다.
         * @details 폴더를 훑어 출력을 정하는 쿠커는 `FileUtil::collectFiles` 대신 이것을 쓴다 — 파일이 생기거나 사라지면 다시 베이크한다.
         *          목록 입력의 id 는 폴더의 절대 경로다(에셋 id 로 줄이지 않는다 — 도메인 폴더는 id 로 줄이면 같은 폴더로 돌아오지 않는다).
         * @return 폴더가 없으면 빈 목록으로 true, 순회가 도중에 멈췄으면(부분 목록 — 구울 것을 빠뜨린다) false 입니다.
         */
        [[nodiscard]] static bool collectFiles( const AbsolutePath& folderPath, string_view extension, vector<AbsolutePath>& outListFile );
        /**
         * @brief 지금 폴더를 훑은 목록 입력의 해시입니다(기록이 새것인지 볼 때). 폴더가 없으면 없음입니다.
         * @return 순회가 도중에 멈췄으면 오류입니다 — 부분 목록의 해시나 "폴더 없음" 으로 접으면 폴더가 없던 기록과 같아질 수 있다.
         */
        [[nodiscard]] static expected<optional<uint64>> computeListingHash( const AbsolutePath& folderPath, string_view extension );
        /**
         * @brief 이미 모은 목록 @p listFile(@p folderPath 아래 파일)의 해시입니다 — 폴더 기준 상대 경로를 정렬해 해시한다. 디스크를 보지 않는다.
         * @details `collectFiles` 는 쿠커에 넘긴 그 목록으로 해시한다. 폴더를 다시 훑으면 두 훑기 사이에 생긴 파일 때문에 쿠커가 쓴 목록과 기록이 다른 스냅숏이 된다.
         */
        static uint64 computeListingHash( const AbsolutePath& folderPath, const vector<AbsolutePath>& listFile );

        /** @brief 디스크 파일 입력 하나를 기록합니다(쿠커가 `AssetIO` 를 거치지 않고 읽은 파일). 경로는 `recordDiskReadInput` 처럼 맞춥니다. 절대 경로를 만들지 못하면 false 입니다. */
        [[nodiscard]] bool recordDiskInput( const DiskPath& diskPath, optional<uint64> contentHash );
        /**
         * @brief 디스크 파일 @p diskPath 의 입력 값입니다(`recordDiskInput` 이 기록하는 것 — 붙인 도메인 · 콘텐츠 루트 아래면 에셋). 만들지 못하면 오류를 남기고 빈 값입니다.
         * @param contentHash 읽은 내용의 해시. 파일이 없으면 없음이다.
         */
        [[nodiscard]] static optional<CookInput> makeDiskInput( const DiskPath& diskPath, optional<uint64> contentHash );
        /** @brief 입력 하나를 기록합니다. 같은 입력이 있으면 처음 것만 둡니다. 바깥 작업에도 기록합니다. */
        void recordInput( const CookInput& input );
        /**
         * @brief 앞서 받아 둔 입력 @p listInput 을 이 스레드의 가장 안쪽 작업에 다시 기록합니다. 작업이 없으면 아무것도 하지 않습니다.
         * @details 한 번 읽은 것을 여러 작업이 나눠 쓰는 묶음(쿠커)이 부른다 — 첫 작업만 입력을 가지면 나머지 작업은 그 파일이 바뀌어도 다시 굽지 않는다.
         */
        static void replayInputs( const vector<CookInput>& listInput );

        const CookJobDesc&       getDesc() const { return _desc; }
        const vector<CookInput>& getInputs() const { return _listInput; }
        /** @brief 지금까지 기록한 입력으로 작업 키를 구합니다. */
        uint64 computeKey() const { return computeKey( _desc, _listInput ); }

        /** @brief 작업 키입니다. `makeKeyDescription` 의 글을 해시합니다. */
        static uint64 computeKey( const CookJobDesc& desc, const vector<CookInput>& listInput );
        /**
         * @brief 작업 키의 기준 글(쿠커 이름 · 코드 지문 · 대상 · 설정 해시 · 출력 이름 · 정렬한 입력 id 와 내용 해시)입니다. 입력은 에셋 id 순서로 정렬하므로 읽은 순서와 관계없습니다.
         * @details DDC 항목 머리에 그대로 적혀 64 비트 키 충돌을 미스로 바꾼다(`DerivedDataCache::find`).
         */
        static string makeKeyDescription( const CookJobDesc& desc, const vector<CookInput>& listInput );
        /** @brief 지금까지 기록한 입력의 키 기준 글입니다. */
        string makeKeyDescription() const { return makeKeyDescription( _desc, _listInput ); }

    private:
        CookJobDesc           _desc;
        vector<CookInput>     _listInput;            ///< 읽은 순서(기록 파일 순서). 중복 판정은 `_uniqueSetKnownSource` 가 한다 — 입력이 N 개여도 기록 한 번이 O(1) 이다
        unordered_set<string> _uniqueSetKnownSource; ///< `_listInput` 의 (종류, id, 확장자) 키 집합 — `_listInput` 에 넣는 자리가 `recordInput` 하나뿐이라 어긋나지 않는다
        CookJob*              _pOuter;
    };
} // namespace sw
