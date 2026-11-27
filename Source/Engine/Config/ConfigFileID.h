/**
 * @file ConfigFileID.h
 * @brief 자리가 정해진 설정 하나입니다. 프로젝트 루트 기준 경로(+ 섹션 이름)와 그 자리가 담는 리플렉션 형식을 함께 듭니다. 읽는 길은 `ConfigSubsystem::readConfig` 하나다.
 * @details 경로 글과 형식이 따로 있으면 부르는 쪽이 JSON 을 손으로 열어 아는 칸만 읽는다. 모르는 키(오타)가 조용히 지나가고 범위 검사가 자리마다 다르다.
 *          형식 하나가 파일 하나를 차지하거나(`PackConfig`), 공용 파일 안의 맨 위 키(섹션) 하나를 차지한다(개발 정책 `Config/Dev/DevConfig.json` — 언리얼 ini 의
 *          `[/Script/Module.Class]` 섹션 · Godot `project.godot` 섹션 자리). 명령줄 · 서버 배포가 경로를 고르는 설정(`readConfigFileInto`)은 이것이 아니다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    /** @brief 개발 전용 정책 파일입니다. DevTools · 에디터 · 쿠커의 작은 정책 형식이 섹션(맨 위 키) 하나씩을 가진다. */
    inline constexpr const utf8* kDevConfigFile = "Config/Dev/DevConfig.json";

    /**
     * @class ConfigFileID
     * @brief 설정 자리의 선언입니다(`static constexpr ConfigFileID<T> kConfigFile{ kDevConfigFile, "_fileWatch" }` — @p T 의 멤버로 둔다).
     */
    template <typename T>
    class ConfigFileID
    {
    public:
        /** @param pPath 프로젝트 루트 기준 경로(글 상수)입니다. 파일 전체가 @p T 다. */
        constexpr explicit ConfigFileID( const utf8* pPath )
            : _pPath{ pPath }
            , _pSection{ nullptr }
        {
        }
        /** @param pSection 파일의 맨 위 키(글 상수)입니다. 그 값 하나가 @p T 다. */
        constexpr ConfigFileID( const utf8* pPath, const utf8* pSection )
            : _pPath{ pPath }
            , _pSection{ pSection }
        {
        }

        /** @brief 로그 · 안내 글에 적을 경로입니다. 읽기는 `ConfigSubsystem::readConfig` 로 한다. */
        constexpr const utf8* getPath() const { return _pPath; }
        /** @brief 섹션 이름입니다. nullptr 이면 파일 전체다. */
        constexpr const utf8* getSection() const { return _pSection; }

    private:
        const utf8* _pPath;
        const utf8* _pSection;
    };
} // namespace sw
