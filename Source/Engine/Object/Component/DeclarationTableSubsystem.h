/**
 * @file Engine/Object/Component/DeclarationTableSubsystem.h
 * @brief 기동 순서의 선언 표 자리입니다 — 마운트된 팩마다 든 태그 표(`<팩>/data/tags.xml`)와 플래그 표(`<팩>/data/flags.xml`)를 읽어 등록 표에 올립니다.
 * @details 읽는 팩은 엔진 · 에디터 · 공용(`common`) · 활성 게임 팩(`GameConfig::_packRoot`) 차례다. 엔진 태그 표만 반드시 있고, 나머지 팩은 표가 없으면 건너뛴다.
 *          팩마다 제 콘텐츠와 그 층 코드가 쓰는 이름만 적는다(언리얼 플러그인 `Config/Tags/*.ini` 와 같다). 같은 이름을 두 팩이 다른 철자로 선언하면 기동이 멈춘다.
 *          태그 · 플래그를 담은 데이터(씬 · 카탈로그 · 조건식)는 모두 기동 뒤에 읽으므로 이 단계가 먼저다. 팩 마운트(`AssetManager`)에 기대므로 그 뒤에 선다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    /** @brief 팩 루트 기준 선언 표 파일 하나입니다. */
    struct DeclarationTableFile
    {
        const utf8* _pPath;                 ///< 팩 루트 기준 경로
        bool        _bRequiredInEnginePack; ///< 엔진 팩에 없으면 기동 · 쿠킹이 멈춘다
    };

    /**
     * @class DeclarationTableSubsystem
     * @brief 팩들의 태그 · 플래그 선언 표를 읽어 올리는 서브시스템입니다. 표가 틀리면 기동을 멈춘다(대신 쓸 표가 없다).
     */
    class SW_API DeclarationTableSubsystem : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "DeclarationTable";

        /** @brief 팩마다 읽는 선언 표입니다. 아무 참조도 표를 가리키지 않으므로 팩 쿠커도 이 목록으로 굽는 팩마다 표를 담는다. */
        static constexpr DeclarationTableFile kArrTableFile[] = {
            { "data/tags.xml",  true},
            {"data/flags.xml", false},
        };

        DeclarationTableSubsystem()           = default;
        ~DeclarationTableSubsystem() override = default;

        DeclarationTableSubsystem( const DeclarationTableSubsystem& )            = delete;
        DeclarationTableSubsystem& operator=( const DeclarationTableSubsystem& ) = delete;

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override {}
        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        span<const utf8* const> getSubsystemDependencies() const override;
    };
} // namespace sw
