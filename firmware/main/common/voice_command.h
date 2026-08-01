#ifndef VOICE_COMMAND_H_
#define VOICE_COMMAND_H_

#ifdef __cplusplus
extern "C" {
#endif

int voice_command_init(void);
bool voice_command_is_configured(void);

/**
 * Record audio and send to NAS for command recognition.
 * Blocks for ~2-3 seconds while recording, then sends HTTP request.
 * Returns: 1 = advance executed, 0 = no command matched, -1 = error
 */
int voice_command_execute(void);

/**
 * Async version — spawns a FreeRTOS task.
 */
void voice_command_execute_async(void);

#ifdef __cplusplus
}
#endif

#endif  // VOICE_COMMAND_H_
