/**
 * @file CookCache.h
 * @brief 쿠킹 출력 하나를 기록(`.cookrec`)과 DDC 를 거쳐 만듭니다. 기록이 새것이면 DDC 의 출력을 다시 쓰고, 아니면 베이크하고 기록과 DDC 를 새로 씁니다.
 * @details 쿠커(씬 · 프리팹 · 레지스트리 · VAT · 내비메시)는 출력 하나마다 `cookFile` 을 부르고, 베이크하는 일은 함수로 넘긴다. 그 함수는 작업 범위(`CookJob`) 안에서
 *          돌므로 읽은 에셋이 모두 입력으로 기록된다.
 *          - 작업은 빈 에셋 캐시로 시작한다(`AssetManager::CacheRegistry::clearAssetCaches`). 앞 작업이 읽어 캐시에 둔 프리팹 · 머티리얼을 쓰면 그 읽기가 이 작업의
 *            입력에서 빠진다 — 캐시마다 기록을 다시 남기게 하는 대신, 캐시가 비어 있다는 것을 작업의 시작 조건으로 둔다.
 *          - 재사용 판정이 찾는 기록은 DDC 의 동작 기록(`DerivedDataCache::readRecord`, 키는 `makeActionKey`)이다. 같은 출력을 다른 설정(클라이언트 · 서버 · 백엔드 · 코드 판)으로
 *            번갈아 구워도 설정마다 기록이 따로라 서로 덮지 않는다(언리얼 DDC 가 플랫폼 · 판을 키에 넣는 자리). 출력마다 하나인 기록은 같은 출력의 다른 설정이 서로 덮었다.
 *          - 쿠킹 축 태그(대상 플랫폼 · 클라이언트 / 서버)는 출력을 바꿀 때만 키에 든다(`CookTagUse`). 입력이 대상에 기대지 않는 글 쿠커의 출력은 태그 없는 키에 기록해 다른 대상의 쿠킹이 되쓴다.
 *          - 쿠킹 폴더 밖 `<기록 루트>/<출력 id>.cookrec` 는 "이 저장소가 만든 출력" 표지다(`removeUnrequestedOutputs`). 쿠킹 폴더의 파일은 모두 팩에 들어간다(`PackCooker`).
 *          - 요청에서 빠진 옛 출력은 쿠킹이 스스로 지운다(`removeUnrequestedOutputs`) — 쿠킹 폴더의 파일은 모두 팩에 들어가서, 사라진 소스의 옛 출력이 남으면 배포본에 실린다.
 *          - 입력을 하나도 기록하지 않은 작업은 실패다. 그 기록은 무엇이 바뀌어도 늘 새것이 된다(쿠커가 `AssetIO` 를 거치지 않고 읽었다는 뜻이다).
 *          - 쿠커 버전은 쿠커 소스 옆의 사람이 올리는 상수다. 출력 형식이나 출력을 바꾸는 코드(기본값, 알고리즘)를 바꾸면 올린다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Engine/Data/Content/CookOutputResult.h"
#include "Dev/Engine/Data/Content/CookSourceRules.h"

#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Content/CookJob.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 쿠킹 축 태그(`platform.windows` · `target.server`)가 작업 키에 드는 조건입니다. 출력을 바꾸는 입력만 키에 둔다 — 대상이 달라도 같은 바이트가 나오는 출력은 한 번만 굽는다.
     * @details 언리얼과 같은 가름이다(기억에 의존): 쿠킹한 패키지는 타깃 플랫폼(WindowsClient · WindowsServer)마다 따로 굽고, 플랫폼을 넘어 되쓰는 것은 키가 빌드 설정뿐인 파생 데이터(텍스처 · 메시 DDC)다.
     *          - `Always` 는 엔진 오브젝트를 짓는 쿠커(씬 · 프리로드 목록 · 프리팹 · 내비메시 · 쿠킹 변환)와 팩의 자리다. 조건 글이 없어도 대상이 출력을 바꾼다 — 서버 호스트는 클라이언트 전용
     *            형식을 건너뛰고(`ClientOnlyTypeTable`) 텍스처 · 오디오를 없는 것으로 읽으며(`AssetPaths::setHostTarget`), 서버 실행 파일은 타입 표도 다르다(`CookReflectionDigest`).
     *            클라이언트 쿠킹본과 바이트가 같은 서버 출력이 많아도 같다는 보장이 입력에 없어 나누지 않는다.
     *          - `InputCondition` 은 입력 글을 떼어 읽어(`DataDocumentUtil::parseData`) 옮기기만 하는 쿠커(번역 표)의 자리다. 태그를 코드로 묻거나, 오브젝트를 짓거나, 덮어쓰기 층을 얹어 읽는
     *            (에셋 id 문맥 — 층 목록은 작업 밖 설정이라 입력에 남지 않는다) 쿠커는 쓰지 않는다. 판정이 입력을 한 번 더 읽으므로 큰 바이너리를 읽는 쿠커에도 맞지 않는다.
     */
    ENUM()
    enum class CookTagUse : uint8
    {
        Always,         ///< 켜진 쿠킹 축 태그가 늘 키에 든다
        InputCondition, ///< 입력이 대상에 기댈 때만 든다(조건 원소를 쓴 글 · 호스트가 읽지 않는 종류 — `CookCache.cpp` 의 `needsCookAxisTags`)
    };

    /** @brief `cookFile` 의 결과입니다. */
    ENUM()
    enum class CookResult : uint8
    {
        Reused,  ///< 기록이 새것이라 DDC 의 출력을 다시 썼다
        Cooked,  ///< 구웠고 기록과 DDC 를 새로 썼다
        Skipped, ///< 베이크하는 함수가 건너뛰었다
        Failed,  ///< 베이크하지 못했다
    };

    /** @struct CookStats @brief 쿠킹 결과 수입니다(로그 요약 · 테스트). */
    struct CookStats
    {
        uint32 _reusedCount{ 0 };
        uint32 _cookedCount{ 0 };
        uint32 _failedCount{ 0 };

        /** @brief 결과 하나를 셉니다. */
        void add( CookResult result )
        {
            _reusedCount += result == CookResult::Reused ? 1u : 0u;
            _cookedCount += result == CookResult::Cooked ? 1u : 0u;
            _failedCount += result == CookResult::Failed ? 1u : 0u;
        }
        /** @brief 쓴 출력(다시 쓰기 · 베이크) 수입니다. */
        uint32 getWrittenCount() const { return _reusedCount + _cookedCount; }
    };

    /** @struct CookPassDesc @brief 쿠커 한 바퀴(`CookCache::cookEachSource`)가 훑을 소스입니다. 쿠커마다 다른 것은 접미사와 소스 하나 굽기뿐이다. */
    struct CookPassDesc
    {
        AbsolutePath        _sourceRoot; ///< 훑을 콘텐츠 루트
        AbsolutePath        _cookedDir;  ///< 출력 루트(`--cooked-dir`)
        vector<string_view> _listSuffix; ///< 구울 저작 소스의 접미사(정적 글자, 대소문자 무시)
    };

    /** @brief 쿠커 한 바퀴가 소스를 돌았는지입니다. 돌지 못한 까닭은 부른 쿠커가 제 로그 id 로 알린다(로그 id 는 글자 상수만 받는다 — `SW_LOG_ERROR_ID`). */
    ENUM()
    enum class CookPassStatus : uint8
    {
        Ran,          ///< 소스를 모두 돌았다
        NoCookedDir,  ///< 출력 루트가 비었다
        NoSourceRoot, ///< 소스 루트가 비었다
        ListFailed,   ///< 소스 루트를 훑지 못했다
    };

    /**
     * @class CookCache
     * @brief 기록 폴더와 DDC 한 쌍입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    class CookCache
    {
    public:
        /** @brief 출력을 쓰면서 그 내용 해시를 함께 센 쿠커(팩 스트림 쓰기)가 `cookStreamedFile` 에 알리는 결과입니다. */
        struct StreamedResult
        {
            CookOutputResult _outputResult{ CookOutputResult::Failed };
            uint64           _outputHash{ 0 }; ///< `Written` 일 때 쓴 파일의 `ContentHash::computeBytesHash` 값
        };

        /** @struct PassResult @brief 쿠커 한 바퀴의 결과입니다. 돌지 못했으면 실패 하나로 센다. */
        struct PassResult
        {
            CookStats             _stats;            ///< 주 출력의 결과 수(요약 로그 · 쿠커가 돌려주는 쓴 수). 곁 출력은 세지 않는다
            unordered_set<string> _uniqueOutputID;   ///< 이 바퀴에서 잡은 출력(`claimOutput`, 소문자)
            uint32                _failedCount{ 0 }; ///< 주 출력 · 곁 출력 · 소스 읽기의 실패 수
            CookPassStatus        _status{ CookPassStatus::Ran };

            /**
             * @brief 이 바퀴에서 출력 @p outputID 를 소스 @p sourceID 의 항목으로 잡습니다. 이미 잡힌 출력이면 오류를 남기고 실패 하나로 센 뒤 false 입니다(굽지 않는다).
             * @details 한 출력을 두 작업이 구우면 기록 · DDC 가 번갈아 덮이고 뒤 작업의 바이트만 남는다(목록 둘이 같은 메시 · 클립을 고른 VAT, 대소문자만 다른 클립 이름).
             *          대소문자를 무시한다 — 대소문자를 가리지 않는 파일 시스템에서는 대소문자만 다른 두 출력이 한 파일이다(쿠킹본 이름이 겹치는 두 프리팹).
             */
            [[nodiscard]] bool claimOutput( string_view outputID, string_view sourceID );
            /**
             * @brief 바퀴를 마친 뒤 결과를 로그로 알리고 실패 수를 @p inoutFailedCount 에 더합니다. 쓴 주 출력 수(`CookStats::getWrittenCount`)를 돌려준다.
             * @details 돌지 못했으면(출력 · 소스 루트 없음, 목록 실패) 오류, 돌았으면 DDC 재사용 · 구움 · 실패 수 요약이다. 쿠커는 로그 글의 이름(@p cookerName, `Prefab cook`)으로 가른다.
             */
            uint32 report( string_view cookerName, const AbsolutePath& sourceRoot, uint32& inoutFailedCount ) const;

            /** @brief 주 출력 하나의 결과를 셉니다. */
            void addOutput( CookResult result )
            {
                _stats.add( result );
                _failedCount += result == CookResult::Failed ? 1u : 0u;
            }
            /** @brief 곁 출력(쿠킹 변환 · 프리로드 목록 …) 하나의 결과를 셉니다. 실패만 센다. */
            void addSideOutput( CookResult result ) { _failedCount += result == CookResult::Failed ? 1u : 0u; }
            /** @brief 출력을 부르기 전의 실패(소스를 읽지 못함 · 겹치는 출력) 하나를 셉니다. */
            void addFailure() { ++_failedCount; }
        };

        REFLECT_BODY( DevReflect );
        CookCache( AbsolutePath recordRootPath, DerivedDataCache derivedDataCache );

        /** @brief 로컬 저장소입니다. 기록은 `<프로젝트>/build/Cache/CookRecord`, DDC 는 `Config/Dev/DevConfig.json:_derivedData` 의 층 목록입니다. 설정을 못 읽으면 오류입니다. */
        [[nodiscard]] static expected<CookCache> makeLocal();

        /**
         * @brief 출력 파일 하나를 만듭니다.
         * @param desc 작업 키의 쿠커 쪽 값입니다(출력 이름은 이 함수가 채운다).
         * @param outputID 쿠킹 폴더 기준 출력 경로입니다(예: `game/maps/hub/x.scene.bin`). 기록 파일 이름이자 작업 키의 출력 이름입니다 — 같은 입력의 출력이 여럿이어도 열쇠가 갈린다.
         * @param outputPath 출력 파일의 경로입니다.
         * @param cook 출력 파일을 @p outputPath 에 쓰고 `CookOutputResult` 을 돌려주는 함수입니다. 빈 에셋 캐시와 작업 범위 안에서 부릅니다.
         * @param tagUse 쿠킹 축 태그가 키에 드는 조건입니다. 글만 옮기는 쿠커가 `InputCondition` 을 넘긴다.
         */
        template <typename CookFunction>
        [[nodiscard]] CookResult cookFile( const CookJobDesc& desc, string_view outputID, const AbsolutePath& outputPath, CookFunction&& cook, CookTagUse tagUse = CookTagUse::Always ) const
        {
            CookJobDesc jobDesc = desc;
            jobDesc._output     = string( outputID );
            if ( reuseFreshOutput( jobDesc, tagUse, outputID, outputPath ) )
                return record( outputID, CookResult::Reused );
            clearAssetCachesForJob();
            CookJob                job( jobDesc );
            const CookOutputResult step = cook();
            return record( outputID, finishCook( job, tagUse, step, outputID, outputPath ) );
        }

        /**
         * @brief `cookFile` 과 같되 베이크하는 함수가 쓰면서 센 출력 해시를 함께 돌려줍니다(`StreamedResult`). 출력을 메모리로 다시 읽지 않는다 — 기록은 그 해시로,
         *        DDC 는 파일 복사로 남긴다(큰 팩, 감사 A-10).
         * @param outputName 작업 키의 출력 이름입니다. 기록 자리(@p outputID)가 빌드 폴더마다 갈려도 같은 이름이면 DDC 를 함께 쓴다.
         */
        template <typename CookFunction>
        [[nodiscard]] CookResult cookStreamedFile( const CookJobDesc& desc, string_view outputID, string_view outputName, const AbsolutePath& outputPath, CookFunction&& cook ) const
        {
            CookJobDesc jobDesc = desc;
            jobDesc._output     = string( outputName );
            if ( reuseFreshOutput( jobDesc, CookTagUse::Always, outputID, outputPath ) )
                return record( outputID, CookResult::Reused );
            clearAssetCachesForJob();
            CookJob              job( jobDesc );
            const StreamedResult streamed = cook();
            return record( outputID, finishStreamedCook( job, streamed, outputID, outputPath ) );
        }

        /**
         * @brief 쿠커 한 바퀴입니다. 루트를 검사하고 @p pass 의 소스를 경로순으로 훑어(`CookSourceRules::collectFilesToCook`) 소스마다 @p cookSource 를 부릅니다.
         * @param cookSource `( const CookSourceFile& source, PassResult& inoutPass )` — 소스 하나의 출력을 `cookFile` 로 만들고 결과를 @p inoutPass 에 센다.
         * @return 돌지 못했으면(`CookPassStatus`) 실패 하나를 센 결과입니다. 로그는 쿠커가 남긴다(돌지 못한 까닭 · 요약).
         * @details 언리얼 `UCookCommandlet` 이 패키지 루프 하나에 종류별 쿠킹을 맡기는 것과 같다. 쿠커는 무엇을 굽는지만 쓴다.
         */
        template <typename SourceFunction>
        [[nodiscard]] PassResult cookEachSource( const CookPassDesc& pass, SourceFunction&& cookSource ) const
        {
            PassResult             result;
            vector<CookSourceFile> listSource;
            result._status = collectPassSources( pass, listSource );
            if ( result._status != CookPassStatus::Ran )
            {
                result.addFailure();
                return result;
            }
            for ( const CookSourceFile& source : listSource )
            {
                cookSource( source, result );
            }
            return result;
        }

        /**
         * @brief 이번 저장소가 요청받지 않은 옛 출력(소스가 사라져 이번 쿠킹이 만들지 않는 것)을 @p cookedDir 에서 지웁니다.
         * @param cookedDir 출력 루트(절대 경로). 출력 파일은 `<cookedDir>/<출력 id>` 입니다.
         * @param outFailedCount 지우지 못한 파일 수입니다(0 으로 시작해 센다).
         * @return 지운 파일 수입니다.
         * @details 쿠킹 폴더의 파일은 모두 팩에 들어가므로(`PackCooker`) 사라진 씬의 낡은 `.scene.bin` 이 남으면 배포본에 실린다. **지우는 것은 기록(`.cookrec`)이 있는
         *          출력뿐**이다 — 이 저장소가 한 번이라도 만든 파일이라, 기록이 없는 파일(소스 트리에 섞인 저작물)은 건드리지 않는다. 건너뛴 출력(`Skipped`)은 요청한
         *          것으로 세지 않아 옛 파일이 지워진다. 실패한 출력은 요청한 것으로 세어 지우지 않는다.
         *          모든 쿠커를 돌린 뒤, 실패가 없을 때만 부른다 — 돌지 않은 쿠커의 출력도 요청에 없는 것으로 보인다. 기록은 남긴다(소스가 돌아오면 DDC 로 다시 쓴다).
         */
        [[nodiscard]] uint32 removeUnrequestedOutputs( const AbsolutePath& cookedDir, uint32& outFailedCount ) const;

        /** @brief 이 저장소가 출력 내용 해시(재사용 판정 · 기록 만들기)에 쓴 시간의 누적(ns)입니다. 쿠킹 요약이 전후 차로 읽는다. */
        int64 getOutputHashNanoseconds() const { return _outputHashNanos; }

    private:
        /**
         * @brief 작업 @p desc 의 대상(`_target`)에 지금 켜진 쿠킹 축 태그(`platform.android,target.client`)를 더한 값입니다. 대상에 기대는 출력의 키다(`CookTagUse`).
         * @details 쿠커가 읽는 글의 조건(`_when`)이 그 값으로 풀린다. 키에 없으면 한 DDC 열쇠에 플랫폼마다 다른 바이트를 번갈아 쓴다 — 쿠커마다 적지 않고 모든 작업이 지나는 여기서 더한다.
         */
        static CookJobDesc addCookAxisTags( const CookJobDesc& desc );
        /**
         * @brief 작업 @p desc(입력을 읽기 전에 아는 값: 쿠커 · 코드 지문 · 대상과 축 태그 · 설정 · 출력 이름)가 출력 @p outputID 를 만드는 동작의 키입니다. DDC 동작 기록의 자리다.
         * @details @p outputID 를 함께 접는다. 팩은 키의 출력 이름(팩 이름)이 빌드 폴더마다 같아도 기록 자리(대상 · 쿠킹 폴더)는 갈라야 남의 스테이징을 입력으로 보지 않는다.
         */
        [[nodiscard]] static uint64 makeActionKey( const CookJobDesc& desc, string_view outputID );
        /** @brief `cookEachSource` 의 루트 검사와 소스 훑기입니다(출력 루트 → 소스 루트 → 훑기 차례). */
        [[nodiscard]] CookPassStatus collectPassSources( const CookPassDesc& pass, vector<CookSourceFile>& outListSource ) const;
        /** @brief 출력 파일의 내용 해시를 `ContentHash::computeFile`(도장이 그대로면 읽지 않는다)로 구하고 든 시간을 `_outputHashNanos` 에 더합니다. 읽지 못하면 오류입니다. */
        [[nodiscard]] expected<uint64> hashOutputFile( const AbsolutePath& outputPath ) const;

        /**
         * @brief 기록이 새것이고 DDC 에 그 출력이 있으면 출력 파일에 쓰고 true 입니다. @p desc 는 태그를 더하기 전의 작업 값입니다.
         * @details `InputCondition` 이면 태그 없는 키의 기록을 먼저 본다 — 입력이 그대로면 어느 대상이 구웠든 같은 바이트다. 없거나 낡았으면 대상별 기록(`addCookAxisTags`)을 본다.
         *          굽게 되는 까닭은 두 기록을 다 본 뒤 한 번만 남긴다(낡은 채 남은 다른 쪽 기록이 되쓴 출력을 "다시 굽는다" 고 알리지 않게).
         */
        [[nodiscard]] bool reuseFreshOutput( const CookJobDesc& desc, CookTagUse tagUse, string_view outputID, const AbsolutePath& outputPath ) const;
        /** @brief 새것으로 판정한 기록 @p record(키는 @p desc 의 것)의 출력을 출력 파일에 둡니다 — 이미 그 바이트면 그대로, 아니면 DDC 에서 옮긴다. 못 옮기면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool restoreRecordedOutput( const CookJobDesc& desc, const CookRecord& record, string_view outputID, const AbsolutePath& outputPath ) const;
        /** @brief 작업이 쓴 출력으로 기록과 DDC 를 씁니다. */
        [[nodiscard]] CookResult finishCook( const CookJob& job, CookTagUse tagUse, CookOutputResult step, string_view outputID, const AbsolutePath& outputPath ) const;
        /** @brief 작업이 쓰면서 센 출력 해시로 기록을 쓰고 출력 파일을 DDC 로 복사합니다. */
        [[nodiscard]] CookResult finishStreamedCook( const CookJob& job, const StreamedResult& streamed, string_view outputID, const AbsolutePath& outputPath ) const;
        /**
         * @brief 출력 파일을 DDC 항목으로, 기록을 DDC 동작 기록과 표지 기록으로 씁니다(항목 뒤에 기록 — 기록이 있으면 항목이 있다). 하나라도 못 쓰면 오류를 남기고 Failed 입니다.
         * @details 기록의 키는 여기서 정한다 — `InputCondition` 이고 읽은 입력이 대상에 기대지 않으면 태그 없는 작업 값, 아니면 태그를 더한 값이다(`reuseFreshOutput` 이 같은 차례로 찾는다).
         */
        [[nodiscard]] CookResult storeCooked( const CookJob& job, CookTagUse tagUse, uint64 outputHash, string_view outputID, const AbsolutePath& outputPath ) const;
        /**
         * @brief 재사용한 출력의 표지 기록이 없으면 씁니다. 못 쓰면 경고하고 false 입니다(다시 굽는다).
         * @details 판정은 DDC 동작 기록만 보므로 기록 루트만 지워졌거나 DDC 를 다른 층에서 받으면 표지 없이 재사용된다. 표지가 없는 출력은 소스가 사라져도
         *          `removeUnrequestedOutputs` 가 지우지 않아 팩에 실린다.
         */
        [[nodiscard]] bool keepOutputMarker( const CookRecord& record, string_view outputID ) const;
        /** @brief 끝난 작업이 기록할 수 있는지 봅니다 — `Skipped` · `Failed` 는 그 결과를, 입력이 없는 작업은 `Failed` 를, 기록할 것이면 nullopt 입니다. */
        [[nodiscard]] static optional<CookResult> validateFinishedJob( const CookJob& job, CookOutputResult step, string_view outputID );
        /** @brief 에셋 캐시를 모두 비웁니다(작업의 시작 조건 — 파일 머리말). */
        static void clearAssetCachesForJob();
        /** @brief 결과 하나를 세고, 요청받은 출력 id 로 적어 둡니다(`Skipped` 는 요청이 아니다). `cookFile` 의 모든 반환이 이것을 지난다 — 한 갈래가 빠지면 멀쩡한 출력이 지워진다. */
        CookResult record( string_view outputID, CookResult result ) const;
        /** @brief 출력 @p outputID 의 표지 기록 파일 경로입니다(파일 머리말 — 재사용 판정은 DDC 의 동작 기록을 본다). */
        FUNCTION( TestCallable )
        AbsolutePath makeRecordPath( string_view outputID ) const;

    private:
        AbsolutePath     _recordRootPath;
        DerivedDataCache _derivedDataCache;
        PROPERTY( NoSave )
        mutable CookStats             _stats;             ///< 결과 수만 센다 — 출력을 만드는 일은 저장소의 상태를 바꾸지 않는다
        mutable unordered_set<string> _uniqueRequestedID; ///< 이 저장소로 `cookFile` 한 출력 id(`removeUnrequestedOutputs` 의 기준)
        mutable int64                 _outputHashNanos;   ///< `hashOutputFile` 에 쓴 시간(ns) — `_tally` 처럼 `cookFile` 을 부르는 스레드에서만 바뀐다
    };
} // namespace sw
