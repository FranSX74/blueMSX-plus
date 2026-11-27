/* blueMSX+ frontends: the text of the Agent Activity panel (see AgentActivity.c). */
#ifndef AGENT_ACTIVITY_H
#define AGENT_ACTIVITY_H

#ifdef __cplusplus
extern "C" {
#endif

#include "ControlClient.h"

#define AGENT_ACTIVITY_COLUMNS    5
#define AGENT_ACTIVITY_CELL_MAX   256
#define AGENT_ACTIVITY_STATUS_MAX 512

const char* agentActivityColumnTitle(int column);
void        agentActivityCell(const CtrlActivityEntry* entry, int column, char* out, int len);
/* Listening or not, the clients connected and how many lines were dropped, one per line. */
void        agentActivityStatus(char* out, int len);
/* Refused, failed, or a write the memory did not keep: drawn in amber. */
int         agentActivityWentWrong(const CtrlActivityEntry* entry);
/* "Off", "Read Only" or "Full", in the menu language. */
const char* agentActivityGateText(int level);

#ifdef __cplusplus
}
#endif

#endif
