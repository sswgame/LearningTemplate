/**
 * @file Engine/Object/Component/TagTableSubsystem.h
 * @brief 기동 순서의 태그 표 자리입니다 — 엔진 태그 표(`engine/data/tags.xml`)를 읽어 태그 등록 표(`TagRegistry`)에 선언합니다.
 * @details 팩 마운트(`AssetManager`)에 기대므로 그 뒤에 선다. 태그를 담은 데이터(씬 · 카탈로그 · 조건식)는 모두 기동 뒤에 읽으므로 이 단계가 먼저다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/Subsystem.h"

namespace sw
{
    /**
     * @class TagTableSubsystem
     * @brief 엔진 태그 표를 읽어 선언하는 서브시스템입니다. 읽지 못하면 기동을 멈춘다(대신 쓸 표가 없다).
     */
    class SW_API TagTableSubsystem : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "TagTable";

        TagTableSubsystem()           = default;
        ~TagTableSubsystem() override = default;

        TagTableSubsystem( const TagTableSubsystem& )            = delete;
        TagTableSubsystem& operator=( const TagTableSubsystem& ) = delete;

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override {}
        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        span<const utf8* const> getSubsystemDependencies() const override;
    };
} // namespace sw
