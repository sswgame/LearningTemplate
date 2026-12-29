/**
 * @file SourcePathUtil.h
 * @brief 소스 파일 경로가 개발 전용 소스(배포 구성이 짓지 않는 자리)인지 컴파일 시간에 가립니다(`SourcePathUtil::isDevelopmentSourcePath`).
 * @details 자리 표와 뿌리 · 폴더 이름은 `Config/Build/DevFolders.json` 하나다(생성 헤더 `sw/config/DevSourceFolders.gen.h`). CMake 와 파이썬도 같은 표를 읽는다.
 *          판정 사례는 `Test/Unit/Core/Base/TestSourcePathUtil.cpp` 의 static_assert 다.
 *          개발 등록 매크로(개발 명령 · 감시 값 · 시나리오 단계 · 디버그 HUD)와 테스트 전역 변수가 제 파일 경로(`source_location`)로 부른다 — 개발 구성에서도 그 밖 파일에 두면 컴파일되지 않는다.
 *          같은 DLL 안의 폴더라 include 게이트로는 가르지 못하고, 유니티 빌드는 파일마다 정의를 달리할 수 없어 경로를 상수로 본다.
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/source_location.h"

#include "sw/config/DevSourceFolders.gen.h"

namespace sw
{
    /** @brief 소스 파일 경로(`source_location::file_name`)가 어느 뿌리 · 폴더에 있는지 컴파일 시간에 가립니다. */
    struct SourcePathUtil
    {
        /** @brief @p pPath 가 @p pPrefix(`/` 구분)로 시작하면 그 뒤를, 아니면 nullptr 을 돌려줍니다. */
        static constexpr const char* matchPrefix( const char* pPath, const char* pPrefix )
        {
            for ( ; *pPrefix != '\0'; ++pPath, ++pPrefix )
            {
                const bool bSame = *pPrefix == '/' ? CharUtil::isPathSeparator( *pPath ) : *pPath == *pPrefix;
                if ( bSame == false )
                    return nullptr;
            }
            return pPath;
        }

        /**
         * @brief @p pPath 가 테스트 소스(`Test/` 아래 폴더)면 true 입니다. 구분자는 `/` · `\` 둘 다 받는다.
         * @details CMake `SW_TEST_SOURCE_REGEX` · 파이썬 `is_test_path` 는 저장소의 `Test/` 아래 전부다. 여기는 저장소 뿌리를 몰라 `Test/<아래 폴더>/` 로 뿌리를 찾는다
         *          (소스 폴더 안의 `Test` 폴더를 뿌리로 읽지 않는다). 아래 폴더 목록(`kArrTestFolderName`)이 디스크와 다르면 생성기가 configure 를 멈춘다.
         */
        static constexpr bool isTestSourcePath( const char* pPath )
        {
            return findSourceRoot( pPath )._bTest;
        }

        /**
         * @brief @p pPath 의 모듈 경로(`Engine/Audio/…`)를 가리킵니다. `Source/` 아래면 그 뒤, `Test/Unit/` 아래면 그 뒤(모듈 경로를 비춘 자리)다. 둘 다 아니면 nullptr 입니다.
         * @details 테스트 케이스를 소스 폴더로 고르는 거르개(`--test-source` · `--test-editor`)가 `Source/<경로>/` 글로 그 짝 `Test/Unit/<경로>/` 의 테스트를 고르게 한다.
         */
        static constexpr const char* findModuleRelativePath( const char* pPath )
        {
            const SourceRoot root = findSourceRoot( pPath );
            if ( root._pRelative == nullptr || root._bTest == false )
                return root._pRelative;
            return matchFolder( root._pRelative, kUnitTestFolderName );
        }

        /**
         * @brief @p pPath 가 표의 자리 아래 `Dev/` 폴더 안(`Source/Dev/` · 게임의 `Dev/`)이면 true 입니다. 에디터 · 테스트 소스는 넣지 않는다.
         * @details 일반 전역 변수 정의(`SW_GLOBAL_VARIABLE`)가 이 자리를 거절한다. 배포가 짓지 않는 개발 도구의 스위치는 테스트용 변수다(에디터 전역 변수 창 · 프리셋에 싣지 않는다).
         */
        static constexpr bool isDevFolderSourcePath( const char* pPath )
        {
            const SourceRoot root = findSourceRoot( pPath );
            if ( root._pRelative == nullptr || root._bTest )
                return false;
            for ( const char* pPrefix : kArrDevFolderPrefix )
            {
                const char* pRest = matchPrefix( root._pRelative, pPrefix );
                if ( pRest == nullptr )
                    continue;
                if ( endsWithFolder( pPrefix, kDevFolderName ) || hasFolder( pRest, kDevFolderName ) )
                    return true;
            }
            return false;
        }

        /**
         * @brief @p pPath 가 개발 전용 소스면 true 입니다. 테스트 소스(`isTestSourcePath`), 마지막 `Source` 폴더 아래에서 모듈 뿌리(DevTools · Editor …) 아래,
         *        표의 자리 아래 `Dev/` 안, 또는 표의 자리 아래 `Editor/` 안이다. 구분자는 `/` · `\` 둘 다 받는다. 소스 뿌리가 경로에 없으면 폴백 없이 false 다.
         * @details 상수식이고 경로를 표의 줄 수만큼 앞에서 훑는다(매크로 하나에 수백 글자 비교).
         */
        static constexpr bool isDevelopmentSourcePath( const char* pPath )
        {
            if ( isTestSourcePath( pPath ) )
                return true;
            const SourceRoot root = findSourceRoot( pPath );
            if ( root._pRelative == nullptr || root._bTest )
                return false;
            const char* pRelative = root._pRelative;
            for ( const char* pRoot : kArrDevModuleRoot )
            {
                if ( matchPrefix( pRelative, pRoot ) != nullptr )
                    return true;
            }
            if ( isDevFolderSourcePath( pPath ) )
                return true;
            for ( const char* pPrefix : kArrEditorFolderPrefix )
            {
                const char* pRest = matchPrefix( pRelative, pPrefix );
                if ( pRest != nullptr && hasFolder( pRest, kEditorFolderName ) )
                    return true;
            }
            return false;
        }

    private:
        /** @brief [@p pBegin, @p pEnd) 가 @p pName 과 같으면 true 입니다. */
        static constexpr bool equalsSegment( const char* pBegin, const char* pEnd, const char* pName )
        {
            for ( ; pBegin != pEnd; ++pBegin, ++pName )
            {
                if ( *pName == '\0' || *pBegin != *pName )
                    return false;
            }
            return *pName == '\0';
        }

        /** @brief @p pPath 가 폴더 @p pName 으로 시작하면 구분자 뒤를, 아니면 nullptr 을 돌려줍니다. */
        static constexpr const char* matchFolder( const char* pPath, const char* pName )
        {
            const char* pRest = matchPrefix( pPath, pName );
            return pRest != nullptr && CharUtil::isPathSeparator( *pRest ) ? pRest + 1 : nullptr;
        }

        /** @brief `/` 로 끝나는 @p pPrefix 의 마지막 폴더가 @p pName 이면 true 입니다(`Dev/` · `…/Dev/`). */
        static constexpr bool endsWithFolder( const char* pPrefix, const char* pName )
        {
            bool        bLastMatches = false;
            const char* pSegment     = pPrefix;
            for ( const char* pCursor = pPrefix; *pCursor != '\0'; ++pCursor )
            {
                if ( CharUtil::isPathSeparator( *pCursor ) )
                {
                    bLastMatches = equalsSegment( pSegment, pCursor, pName );
                    pSegment     = pCursor + 1;
                }
            }
            return bLastMatches;
        }

        /** @brief @p pPath 의 폴더(마지막 조각인 파일 이름은 빼고) 가운데 이름이 @p pName 인 것이 있으면 true 입니다. */
        static constexpr bool hasFolder( const char* pPath, const char* pName )
        {
            const char* pSegment = pPath;
            for ( const char* pCursor = pPath; *pCursor != '\0'; ++pCursor )
            {
                if ( CharUtil::isPathSeparator( *pCursor ) )
                {
                    if ( equalsSegment( pSegment, pCursor, pName ) )
                        return true;
                    pSegment = pCursor + 1;
                }
            }
            return false;
        }

        /** @brief 소스 뿌리 아래를 가리키는 자리와 그 뿌리가 테스트 뿌리(`Test/`)인지입니다. */
        struct SourceRoot
        {
            const char* _pRelative{ nullptr }; ///< 뿌리 바로 아래(`Source/` 면 모듈 경로, `Test/` 면 아래 폴더(`Unit/` …)부터)
            bool        _bTest{ false };
        };

        /** @brief @p pPath 가 테스트 뿌리 아래 폴더(`kArrTestFolderName`)로 시작하면 true 입니다. */
        static constexpr bool startsWithTestFolder( const char* pPath )
        {
            for ( const char* pName : kArrTestFolderName )
            {
                if ( matchFolder( pPath, pName ) != nullptr )
                    return true;
            }
            return false;
        }

        /**
         * @brief 마지막 `Source/` 와 마지막 `Test/<아래 폴더>/` 가운데 뒤에 나온 뿌리를 찾습니다(체크아웃 경로에 든 같은 이름은 세지 않는다).
         * @details `Test` 는 뒤 폴더까지 맞아야 뿌리다. 소스 폴더 안에 `Test` 라는 폴더가 생겨도 테스트로 읽지 않는다.
         *          `Source/…/Test/Unit/…` 처럼 아래 폴더까지 겹치면 뒤의 것이 뿌리다(그런 폴더는 없다). 앞의 `Source/` 를 뿌리로 고정하면
         *          `D:/Source/<저장소>/Test/Unit/…` 처럼 받은 저장소의 테스트가 소스로 읽힌다.
         */
        static constexpr SourceRoot findSourceRoot( const char* pPath )
        {
            SourceRoot  root;
            const char* pSegment = pPath;
            for ( const char* pCursor = pPath; *pCursor != '\0'; ++pCursor )
            {
                if ( CharUtil::isPathSeparator( *pCursor ) == false )
                    continue;
                if ( equalsSegment( pSegment, pCursor, kSourceFolderName ) )
                    root = SourceRoot{ pCursor + 1, false };
                else if ( equalsSegment( pSegment, pCursor, kTestFolderName ) && startsWithTestFolder( pCursor + 1 ) )
                    root = SourceRoot{ pCursor + 1, true };
                pSegment = pCursor + 1;
            }
            return root;
        }
    };
} // namespace sw

/**
 * @brief 개발 등록 매크로(`pMacroName`)를 쓴 파일이 개발 전용 소스인지 컴파일에서 봅니다. 등록 매크로의 개발 구성 정의가 맨 앞에 둔다.
 * @details 배포 구성은 그 매크로 자체가 오류다(배포는 개발 전용 소스를 짓지 않는다). 개발 구성도 이 검사로 같은 자리를 지킨다 — 개발 빌드에서 바로 드러난다.
 */
#define SW_DEV_REGISTRATION_PATH_CHECK( pMacroName ) static_assert( ::sw::SourcePathUtil::isDevelopmentSourcePath( ::sw::source_location::current().file_name() ), pMacroName " belongs in a development-only source (a folder of Config/Build/DevFolders.json, or the test root)" )
