/**
 * @file CookRecord.h
 * @brief 쿠킹 작업 하나의 기록(`<출력>.cookrec`)과 파생 데이터 캐시(DDC)입니다. 다음 쿠킹은 기록의 입력만 다시 해시해 같으면 DDC 의 출력을 그대로 씁니다.
 * @details 기록은 키, 출력 해시, 입력(에셋 id 와 내용 해시) 목록을 글로 적는다. 판정은 파일 시각이 아니라 내용 해시다(`ContentHash`).
 *          기록이 없거나 형식이 다르거나(머리 줄) 깨졌으면 다시 베이크한다 — 옛 형식을 읽지 않는다.
 *          DDC 는 버킷마다 키의 내용 주소 폴더(`<층 루트>/<버킷>/<키 앞 두 글자>/<키>`)의 층 목록이다(`Config/Dev/DevConfig.json:_derivedData` — 로컬 `<프로젝트>/build/Cache/DDC`, 공유는 환경 변수 `SW_SHARED_DDC`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/CookJob.h"
#include "Engine/System/Config/ConfigFileID.h"

#include "sw/config/ScriptReadKeys.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    /**
     * @struct CookRecord
     * @brief 작업 하나의 기록입니다.
     */
    REFLECT( DevReflect )
    struct SW_API CookRecord
    {
        REFLECT_BODY( DevReflect );
        /** @brief 기록 파일 머리 줄의 앞말입니다. 머리 줄은 `SWCOOKREC <kCookFormat 의 판>` 이다(`makeHeader`). */
        static constexpr string_view kHeaderTag{ "SWCOOKREC" };
        /** @brief 기록 파일 확장자입니다(출력 표지 `<출력 id>.cookrec`, DDC 의 동작 기록 `<키>.cookrec`). */
        static constexpr string_view kExtension{ ".cookrec" };

        uint64            _key{ 0 };
        uint64            _outputHash{ 0 };
        vector<CookInput> _listInput;

        /** @brief 출력 해시를 이미 구했을 때의 기록 만들기입니다(`CookCache` 가 시간을 재며 한 번만 해시한다 — 바이트를 다시 훑지 않는다). */
        static CookRecord make( const CookJob& job, uint64 outputHash );
        /** @brief 작업 값 @p desc 와 입력으로 만듭니다. 키는 `CookJob::computeKey( desc, listInput )` 입니다(대상 태그를 더한 값으로 적는 `CookCache` 가 쓴다). */
        static CookRecord make( const CookJobDesc& desc, const vector<CookInput>& listInput, uint64 outputHash );

        /** @brief 기록을 글로 씁니다. */
        [[nodiscard]] bool write( const AbsolutePath& absPath ) const;
        /**
         * @brief 기록을 읽습니다. 파일이 없으면 false(조용히 — 처음 베이크하는 작업), 머리 줄이 다르거나 줄이 깨졌으면 이유를 경고하고 false 입니다.
         */
        [[nodiscard]] static bool read( const AbsolutePath& absPath, CookRecord& outRecord );

        /**
         * @brief 이 기록의 출력을 다시 써도 되는지 판정합니다. 입력마다 지금 내용 해시가 기록과 같고, @p desc 로 다시 구한 키가 기록의 키와 같아야 합니다.
         * @details 키 비교가 쿠커 버전 · 대상 · 설정이 바뀐 것을 잡는다. 입력 경로는 에셋 id 라 워크트리가 달라도 같은 기록이 맞는다.
         */
        bool isFresh( const CookJobDesc& desc ) const;
        /** @brief 지금 해시가 기록과 다른 첫 입력입니다. 모두 같으면 nullptr 입니다(다시 베이크하는 이유를 알릴 때). 입력 파일을 해시하므로 한 판정에 한 번만 부른다. */
        const CookInput* findChangedInput() const;
        /** @brief @p desc 로 다시 구한 키가 기록의 키와 같으면 true 입니다(입력 파일은 읽지 않는다). `isFresh` = 바뀐 입력 없음 + 이것. */
        bool isKeyCurrent( const CookJobDesc& desc ) const;

    private:
        /** @brief 지금 판의 머리 줄입니다. */
        FUNCTION( TestCallable )
        static string makeHeader();
    };

    /** @enum DerivedDataBucket @brief DDC 를 여는 칸입니다(언리얼 `FCacheBucket`) — 칸마다 폴더와 크기 상한이 따로라 한 종류가 다른 종류의 자리를 밀어내지 않는다. 폴더 이름은 열거자 이름이다. */
    ENUM()
    enum class DerivedDataBucket : uint8
    {
        Cook,   ///< 쿠킹 출력(`CookCache`)
        Import, ///< 원본 임포트 결과 묶음
        Shader, ///< 셰이더 바이트코드와 컴파일 기록
        Count,
    };

    /** @enum DerivedDataAccess @brief DDC 층에 이 머신이 쓸 수 있는지입니다. */
    ENUM()
    enum class DerivedDataAccess : uint8
    {
        ReadOnly,  ///< 찾기만 한다(공유 층의 기본 — 쓰기는 설정이 허락한 머신만)
        ReadWrite, ///< 찾고, 미스 뒤 출력 · 뒤 층 히트를 채운다
    };

    /** @enum DerivedDataEntryState @brief 항목 파일 하나를 검증한 결과입니다(로그는 부르는 쪽이 정한다 — 찾기는 경고, 쓰기 전 확인은 조용히). */
    ENUM()
    enum class DerivedDataEntryState : uint8
    {
        Missing,        ///< 파일이 없다
        Unreadable,     ///< 있는데 읽지 못했다
        InvalidFormat,  ///< 머리가 형식이 아니다(옛 형식 · 잘린 파일)
        KeyCollision,   ///< 같은 64 비트 키를 다른 작업(서술)이 썼다
        PayloadCorrupt, ///< 본문이 머리의 해시와 다르다
        Valid,          ///< 서술이 같고 본문 해시가 맞다
    };

    /** @struct DerivedDataLayer @brief DDC 층 하나(폴더 루트와 쓰기 권한)입니다. */
    struct DerivedDataLayer
    {
        AbsolutePath      _rootPath; ///< 버킷 폴더(형식 — 항목 경로를 글로 잇고 다시 올리지 않는다)
        DerivedDataAccess _access{ DerivedDataAccess::ReadOnly };
    };

    /** @struct DerivedDataLayerSettings @brief 설정의 층 한 줄입니다. 폴더와 환경 변수 중 정확히 하나를 적는다. */
    REFLECT()
    struct SW_API DerivedDataLayerSettings
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name;
        PROPERTY( Required )
        string _root; ///< 파생 데이터 루트(`ProcessRoots::_cache`) 기준 폴더
        PROPERTY( Required )
        string _rootEnvironment; ///< 머신마다 다른 절대 경로를 담은 환경 변수 — 비었으면 그 층은 없는 것이다
        PROPERTY( Required )
        DerivedDataAccess _access{ DerivedDataAccess::ReadOnly };
    };

    /** @struct DerivedDataSettings @brief DDC 설정(`Config/Dev/DevConfig.json:_derivedData`)입니다. */
    REFLECT()
    struct SW_API DerivedDataSettings
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<DerivedDataSettings> kConfigFile{ kDevConfigFile, DevConfigSection::kDerivedData };

        PROPERTY( Required )
        vector<DerivedDataLayerSettings> _listLayer; ///< 앞이 먼저(로컬 · 공유)

        /** @brief 층이 하나 이상이고 층마다 자리가 하나인지 봅니다(`ConfigReader::readConfig` 가 부른다). */
        void validate( ValidationContext& context ) const;
    };

    /**
     * @class DerivedDataCacheConstructKey
     * @brief 층 목록을 직접 받는 DDC 생성자의 열쇠입니다. 제품 코드는 `DerivedDataCache::open` 만 만들고, 테스트는 `PassKeyAccess<DerivedDataCacheConstructKey>` 를 물려받아 임시 폴더 층으로 만든다.
     */
    class DerivedDataCacheConstructKey : public PassKey
    {
        friend class DerivedDataCache;
        friend class PassKeyAccess<DerivedDataCacheConstructKey>; // 테스트의 접근 형식
        explicit DerivedDataCacheConstructKey() = default;
    };

    /**
     * @class DerivedDataCache
     * @brief 키로 쿠킹 · 임포트 출력을 저장하고 찾는 폴더 층 목록입니다(앞이 먼저 — 로컬, 공유).
     * @details 언리얼 `DerivedDataBackendGraph` 의 파일 시스템 계층 꼴이다. 뒤 층에서 찾으면 앞의 쓰기 가능 층에 채운다.
     *          항목은 머리(형식 · 키 서술 길이 · 본문 해시) + 키 서술 + 본문이다. 서술이 글자 그대로 같고 본문 해시가 맞을 때만 히트다 — 64 비트 키 충돌과
     *          다른 머신이 쓴 깨진 바이트(공유 층은 신뢰 경계)가 조용히 틀린 산출물 대신 미스 + 경고가 된다.
     *          폴더가 아닌 백엔드(HTTP · 버킷)는 호스팅이 정해질 때 가상 인터페이스로 낸다 — 지금은 층이 모두 폴더다.
     *          쓰기는 임시 파일 + 원자 교체(`AtomicFileWriter`, 본문을 조각으로 흘린다)이고, 같은 서술 · 같은 본문의 항목이 이미 있으면 그대로 둔다. 같은 내용의 원본 둘(병렬 임포트) ·
     *          같은 셰이더를 함께 컴파일하는 프로세스가 한 파일을 다투지 않고, 교체를 진 쪽도 이긴 쪽의 같은 항목을 보면 성공이다.
     *          여는 길은 `open( 버킷 )` 하나다. 쿠킹 · 임포트 · 셰이더 컴파일이 같은 층 설정을 쓴다.
     *          기록(`readRecord` · `writeRecord`)은 입력을 컴파일해야 아는 작업(셰이더)의 "동작 키 → 기록" 이다 — 기록의 입력이 새것이면 그 키로 항목을 찾는다.
     *          정리는 언리얼 Zen 캐시처럼 엔진 밖 프로세스(`py -3 -m Scripts clean-dev-caches`, 정책 `Config/Dev/DevConfig.json:_cacheEviction`)가 맡고, 엔진은 히트한 항목의 시각만 올린다.
     */
    REFLECT( DevReflect )
    class SW_API DerivedDataCache
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 항목 머리의 형식 글입니다. 형식을 바꾸면 올린다 — 옛 항목은 미스가 된다. */
        static constexpr string_view kEntryHeader{ "SWDDC 0" };
        DerivedDataCache( vector<DerivedDataLayer> listLayer, const DerivedDataCacheConstructKey& );
        /**
         * @brief @p bucket 칸을 `Config/Dev/DevConfig.json:_derivedData` 의 층 목록으로 엽니다. 파일이 없거나 칸이 틀리면 오류입니다(폴백 없음).
         * @details 층은 `_root`(파생 데이터 루트 `ProcessRoots::_cache` 기준 폴더)나 `_rootEnvironment`(머신마다 다른 절대 경로를 담은 환경 변수) 중 하나를 쓴다.
         *          환경 변수가 없거나 비었으면 그 층은 없는 것이다(로그 `DDC.SharedLayerOff` — 층은 선택 항목이지 필수 값이 아니다).
         *          `-ddc-dir=<폴더>` 를 주면 층 목록 대신 그 폴더 하나(쓰기 가능)다. 빈 캐시에서 굽는 테스트가 함께 쓰는 캐시를 건드리지 않게 한다.
         */
        [[nodiscard]] static expected<DerivedDataCache> open( DerivedDataBucket bucket );

        /**
         * @brief 키의 출력을 앞 층부터 찾아 @p outBytes 에 담습니다. 머리의 서술이 @p keyDescription 과 같고 본문 해시가 맞을 때만 true 이고, 뒤 층 히트는 앞의 쓰기 가능 층에 채웁니다.
         * @details 이미 메모리에 드는 작은 출력(셰이더 바이트코드 · 임포트 결과 묶음)의 자리다. 큰 출력(쿠킹 팩)은 파일 꼴을 쓴다 — 통째로 들지 않는다.
         */
        [[nodiscard]] bool tryGet( uint64 key, string_view keyDescription, vector<uint8>& outBytes ) const;
        /**
         * @brief `tryGet` 의 파일 꼴입니다 — 본문을 조각으로 흘려 @p outputPath 에 원자적으로 씁니다(부모 폴더를 만든다). 본문 해시가 맞을 때만 바꿔 끼우고 true 입니다.
         * @details 출력을 메모리로 들지 않는다(쿠킹 출력 · 큰 팩). 어긋난 항목은 @p outputPath 를 건드리지 않는다.
         */
        [[nodiscard]] bool tryGet( uint64 key, string_view keyDescription, const AbsolutePath& outputPath ) const;
        /** @brief 키의 출력을 쓰기 가능 층 모두에 씁니다. 읽기 전용 층은 건드리지 않습니다. 쓰기 가능 층 하나라도 못 쓰면 false 입니다. */
        [[nodiscard]] bool store( uint64 key, string_view keyDescription, const vector<uint8>& bytes ) const;
        /** @brief `store` 의 파일 꼴입니다 — 파일 @p sourcePath 를 조각으로 읽어 항목으로 씁니다(메모리로 들지 않는다). */
        [[nodiscard]] bool store( uint64 key, string_view keyDescription, const AbsolutePath& sourcePath ) const;
        /** @brief 동작 키 @p actionKey 의 기록을 앞 층부터 찾아 읽습니다(뒤 층 히트는 채우지 않는다 — 다음 쓰기가 채운다). 새것인지는 부르는 쪽이 `CookRecord::isFresh` 로 봅니다. */
        [[nodiscard]] bool readRecord( uint64 actionKey, CookRecord& outRecord ) const;
        /** @brief 동작 키의 기록을 쓰기 가능 층 모두에 씁니다. 하나라도 못 쓰면 false 입니다. */
        [[nodiscard]] bool writeRecord( uint64 actionKey, const CookRecord& record ) const;
        /** @brief 층 @p layerIndex 의 키 파일 경로입니다. */
        [[nodiscard]] AbsolutePath      makePath( size_t layerIndex, uint64 key ) const;
        const vector<DerivedDataLayer>& getLayers() const { return _listLayer; }

    private:
        /** @brief 층 @p layerIndex 의 기록 파일 경로입니다(항목 옆 `<키>.cookrec`). */
        [[nodiscard]] AbsolutePath makeRecordPath( size_t layerIndex, uint64 actionKey ) const;
        /** @brief 항목 파일 @p path 를 검증합니다. Valid 면 @p outBytes 에 본문을, @p outPayloadHash 에 본문 해시(`ContentHash::computeBytesHash( outBytes )` 와 같은 값)를 담습니다. 로그를 남기지 않습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static DerivedDataEntryState validateEntry( const AbsolutePath& path, string_view keyDescription, vector<uint8>& outBytes, uint64& outPayloadHash );

    private:
        vector<DerivedDataLayer> _listLayer;
    };
} // namespace sw
