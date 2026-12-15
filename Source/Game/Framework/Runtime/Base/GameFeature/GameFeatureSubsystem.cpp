#include "pch.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Module/ModuleSubsystemRegistrar.h"

namespace sw
{
    GameFeatureSubsystem::GameFeatureSubsystem()
        : _registration{ "GameFeatureSubsystem", RegistrationOrder::Insertion, true, TextCase::IgnoreCase }
    {
    }

    Subscription GameFeatureSubsystem::subscribeEntry( const GameFeatureRegistration* pRegistration )
    {
        const auto getName = []( const GameFeatureRegistration& registration )
        { return registration._pName; };
        const auto hasActivate = []( const GameFeatureRegistration& registration )
        { return registration._pActivate != nullptr; };
        if ( validateRegistration( pRegistration, "Game feature", getName, hasActivate ) == false )
            return {};
        return _registration.addSubscribed( pRegistration, "Game feature", pRegistration->_pName );
    }

    const GameFeatureRegistration* GameFeatureSubsystem::findFeature( string_view name ) const
    {
        return _registration.findByName( name );
    }

    /**
     * 키트 모듈의 등록자(`SW_GAME_FEATURE`)가 붙는 곳 — 프로세스 범위다. 등록은 다른 모듈(키트)의 이미지와 수명이 같아, 엔진 범위(기동 단계와 함께 모듈 내리기보다
     * 먼저 내려간다)에 두면 키트가 내려가며 뗄 때 레지스트리가 이미 없어 멈췄다(`--check-text` 종료).
     */
    SW_MODULE_SUBSYSTEM( Process, Process, GameFeatureSubsystem, GameFeatureSubsystem );
} // namespace sw
