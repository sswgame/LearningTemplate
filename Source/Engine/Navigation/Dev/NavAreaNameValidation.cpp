#include "pch.h"

#include "Engine/Navigation/Scene/NavAreaNameValidation.h"

#include "Core/Container/string.h"

#include "Engine/Navigation/NavMeshSettings.h"
#include "Engine/Reflection/ReflectionValidation.h"

namespace sw
{
    void NavAreaNameValidation::validate( ValidationContext& context, const utf8* pFieldName, const hashed_string& name )
    {
        if ( name.empty() == false && NavMeshSettings::getDefault().findAreaIndex( name ).has_value() == false )
        {
            fixed_string<constant::buffer::kMax512> message;
            formatstring( message.data(), message.capacity(), "%# names '%#', which is not in the navigation areas (navmeshsettings.xml) - it bakes as plain ground", pFieldName, name.c_str() );
            context.addError( message );
        }
    }
} // namespace sw
