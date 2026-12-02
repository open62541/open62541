/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef UA_CLI_UTIL_H_
#define UA_CLI_UTIL_H_

#include <open62541/types.h>

static inline const char *
uaCliNodeClassName(UA_NodeClass nodeClass) {
    switch(nodeClass) {
    case UA_NODECLASS_OBJECT:        return "Object       ";
    case UA_NODECLASS_VARIABLE:      return "Variable     ";
    case UA_NODECLASS_METHOD:        return "Method       ";
    case UA_NODECLASS_OBJECTTYPE:    return "ObjectType   ";
    case UA_NODECLASS_VARIABLETYPE:  return "VariableType ";
    case UA_NODECLASS_REFERENCETYPE: return "ReferenceType";
    case UA_NODECLASS_DATATYPE:      return "DataType     ";
    case UA_NODECLASS_VIEW:          return "View         ";
    default:                         return "Unspecified  ";
    }
}

#endif /* UA_CLI_UTIL_H_ */
