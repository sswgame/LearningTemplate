/**
 * @file ModuleBuildID.h
 * @brief 실행 파일 · DLL 의 빌드 id — 심볼(PDB · 디버그 정보)과 덤프를 짝짓는 열쇠입니다.
 * @details Windows 는 PE 디버그 디렉터리의 CodeView(RSDS) 서명(GUID + age)과 PDB 경로, 리눅스는 ELF `NT_GNU_BUILD_ID` 노트입니다. 미니덤프의 모듈 목록에
 *          같은 값이 들어 있어, 심볼 서버(`symstore` · Sentry · Backtrace)는 이 열쇠로 덤프에 맞는 심볼을 찾습니다. 크래시 보고 묶음은 실행 파일의 열쇠를 적고
 *          (덤프가 없는 리눅스는 이것으로 심볼을 찾는다), "같은 빌드인가" 는 이미지들의 열쇠를 접은 `foldBuildID` 가 답합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @struct ModuleBuildID
     * @brief 모듈 하나의 빌드 id 입니다.
     */
    struct SW_API ModuleBuildID
    {
        string _id{};         ///< 심볼 서버 열쇠 — Windows `<GUID 32 자리><age 16진>`(symstore 디렉터리 이름), 리눅스 build-id 16진
        string _debugFile{};  ///< Windows 는 링커가 적은 PDB 경로, 리눅스는 비어 있다
        string _modulePath{}; ///< 모듈 파일 경로

        bool isValid() const { return _id.empty() == false; }

        /**
         * @brief @p pAddressInside 를 담은 모듈의 빌드 id 입니다. nullptr 이면 호스트 코드 이미지입니다 — 실행 파일이고, Windows 부트스트랩 실행 파일이면 그것이 올린
         *        `Bin/Modules/<이름>Main.dll` 이다(`HostEntry::kCodeImageSymbolName`). 찾지 못하면(서명 없는 링크) 빈 값입니다.
         * @details 디스크를 읽지 않습니다 — 올라온 라이브러리의 머리에서 읽습니다.
         */
        static ModuleBuildID find( const void* pAddressInside );

        /**
         * @brief 이 실행의 빌드 id 입니다. 호스트 코드 이미지(`find( nullptr )`), 이 코드가 든 이미지(엔진), @p listImageAddress 의 주소가 든 이미지의 열쇠를 겹치지 않게 열쇠 순으로 FNV-1a 64 에 접습니다.
         * @details 크래시 문맥 · 텔레메트리 · 리플레이가 모두 이 값을 쓴다(`ModuleRegistrationHostSubsystem::findThisBuildID` 가 올린 모듈의 주소를 넘긴다). 같은 열쇠는 한 번만 세므로
         *          모듈을 실행 파일에 정적으로 링크한 배포는 모듈이 오르기 전(크래시 처리기 기동)과 뒤(리플레이 기록)의 값이 같다. 언리얼은 모든 모듈이 같은 BuildId
         *          (`.modules` 매니페스트)여야 올리고, 여기는 이미지마다 있는 링크 서명을 접는다.
         * @return 이미지 하나라도 열쇠가 없으면(웹 wasm 에는 ELF 노트가 없다) 비어 있습니다. 폴백 값을 두면 다른 빌드를 같다고 보게 된다.
         */
        [[nodiscard]] static optional<uint64> foldBuildID( const vector<const void*>& listImageAddress );
        /** @brief 이미 찾은 이미지 열쇠(`_id`) @p listImageKey 로 `foldBuildID` 와 같은 값을 냅니다. 모듈을 많이 올린 쪽이 이미지마다 OS 에 다시 묻지 않게 한다. */
        [[nodiscard]] static optional<uint64> foldImageKeys( vector<string> listImageKey );
    };
} // namespace sw
