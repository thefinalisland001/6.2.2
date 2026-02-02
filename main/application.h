#ifndef _APPLICATION_H_
#define _APPLICATION_H_

#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/task.h>
#include <esp_timer.h>

#include <string>
#include <mutex>
#include <deque>
#include <memory>

#include "protocol.h"
#include "ota.h"
#include "audio_service.h"
#include "device_state.h"
#include "device_state_machine.h"

// Main event bits
#define MAIN_EVENT_SCHEDULE             (1 << 0)
#define MAIN_EVENT_SEND_AUDIO           (1 << 1)
#define MAIN_EVENT_WAKE_WORD_DETECTED   (1 << 2)
#define MAIN_EVENT_VAD_CHANGE           (1 << 3)
#define MAIN_EVENT_ERROR                (1 << 4)
#define MAIN_EVENT_ACTIVATION_DONE      (1 << 5)
#define MAIN_EVENT_CLOCK_TICK           (1 << 6)
#define MAIN_EVENT_NETWORK_CONNECTED    (1 << 7)
#define MAIN_EVENT_NETWORK_DISCONNECTED (1 << 8)
#define MAIN_EVENT_TOGGLE_CHAT          (1 << 9)
#define MAIN_EVENT_START_LISTENING      (1 << 10)
#define MAIN_EVENT_STOP_LISTENING       (1 << 11)
#define MAIN_EVENT_STATE_CHANGED        (1 << 12)
#define MAIN_EVENT_LONG_PRESS           (1 << 13)

// 触摸片相关事件位
#define MAIN_EVENT_EMOTION_RESTORE      (1 << 14)  // 表情恢复事件位
#define MAIN_EVENT_EMOTION_SAD          (1 << 15)  // 难过表情事件位
#define MAIN_EVENT_TOUCH_TIMEOUT        (1 << 16)  // 连续触摸超时事件位
#define MAIN_EVENT_TOUCH_DETECTED       (1 << 17)  // 触摸事件位
#define MAIN_EVENT_BUTTON_PRESSED       (1 << 18)  // 按键按下事件位

// IO46 按键相关事件位
#define MAIN_EVENT_BTN_CLICK            (1 << 19)  // 按键单击事件位（打断/开始聆听）
#define MAIN_EVENT_BTN_LONG_PRESS       (1 << 20)  // 按键长按事件位（进入配网/切换网络）


enum AecMode {
    kAecOff,
    kAecOnDeviceSide,
    kAecOnServerSide,
};

class Application {
public:
    static Application& GetInstance() {
        static Application instance;
        return instance;
    }
    // Delete copy constructor and assignment operator
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    /**
     * Initialize the application
     * This sets up display, audio, network callbacks, etc.
     * Network connection starts asynchronously.
     */
    void Initialize();

    /**
     * Run the main event loop
     * This function runs in the main task and never returns.
     * It handles all events including network, state changes, and user interactions.
     */
    void Run();

    DeviceState GetDeviceState() const { return state_machine_.GetState(); }
    bool IsVoiceDetected() const { return audio_service_.IsVoiceDetected(); }
    
    /**
     * Request state transition
     * Returns true if transition was successful
     */
    bool SetDeviceState(DeviceState state);

    /**
     * Schedule a callback to be executed in the main task
     */
    void Schedule(std::function<void()>&& callback);

    /**
     * Alert with status, message, emotion and optional sound
     */
    void Alert(const char* status, const char* message, const char* emotion = "", const std::string_view& sound = "");
    void DismissAlert();

    void AbortSpeaking(AbortReason reason);

    /**
     * Toggle chat state (event-based, thread-safe)
     * Sends MAIN_EVENT_TOGGLE_CHAT to be handled in Run()
     */
    void ToggleChatState();

    /**
     * Start listening (event-based, thread-safe)
     * Sends MAIN_EVENT_START_LISTENING to be handled in Run()
     */
    void StartListening();

    /**
     * Stop listening (event-based, thread-safe)
     * Sends MAIN_EVENT_STOP_LISTENING to be handled in Run()
     */
    void StopListening();

    void Reboot();
    void WakeWordInvoke(const std::string& wake_word);
    bool UpgradeFirmware(const std::string& url, const std::string& version = "");
    bool CanEnterSleepMode();
    void SendMcpMessage(const std::string& payload);
    void SetAecMode(AecMode mode);
    AecMode GetAecMode() const { return aec_mode_; }
    void PlaySound(const std::string_view& sound);
    AudioService& GetAudioService() { return audio_service_; }
    
    /**
     * Turn on LED with specified brightness
     * @param brightness LED brightness (0-100), 100 for LED1, 50 for LED2
     */
    void TurnOnLed(uint8_t brightness);
    
    /**
     * Handle long press event (event-based, thread-safe)
     * Sends MAIN_EVENT_LONG_PRESS to be handled in Run()
     */
    void OnLongPress();
    
    /**
     * Reset protocol resources (thread-safe)
     * Can be called from any task to release resources allocated after network connected
     * This includes closing audio channel, resetting protocol and ota objects
     */
    void ResetProtocol();

    // 触摸片相关接口
    /**
     * 触发表情恢复事件（线程安全）
     */
    void TriggerEmotionRestore();
    
    /**
     * 触发难过表情事件（线程安全）
     */
    void TriggerEmotionSad();
    
    /**
     * 触发连续触摸超时事件（线程安全）
     */
    void TriggerTouchTimeout();
    
    /**
     * 触发触摸检测事件（线程安全）
     */
    void TriggerTouchDetected();
    
    /**
     * 触发按键按下事件（线程安全）
     */
    void TriggerButtonPressed();
    
    /**
     * 设置搞怪表情和播放音频
     */
    void SetFunnyEmotion();
    
    /**
     * 设置开心表情和播放音频
     */
    void SetHappyEmotion();
    
    /**
     * 恢复默认表情
     */
    void RestoreDefaultEmotion();
    
    /**
     * 设置难过表情和播放音频
     */
    void SetSadEmotion();

    // IO46 按键相关接口
    /**
     * 触发按键单击事件（线程安全）
     * 用于打断或开始聆听
     */
    void TriggerButtonClick();
    
    /**
     * 触发按键长按事件（线程安全）
     * 用于进入配网模式或切换网络类型
     */
    void TriggerButtonLongPress();

private:
    Application();
    ~Application();

    std::mutex mutex_;
    std::deque<std::function<void()>> main_tasks_;
    std::unique_ptr<Protocol> protocol_;
    EventGroupHandle_t event_group_ = nullptr;
    esp_timer_handle_t clock_timer_handle_ = nullptr;
    DeviceStateMachine state_machine_;
    ListeningMode listening_mode_ = kListeningModeAutoStop;
    AecMode aec_mode_ = kAecOff;
    std::string last_error_message_;
    AudioService audio_service_;
    std::unique_ptr<Ota> ota_;

    bool has_server_time_ = false;
    bool aborted_ = false;
    bool assets_version_checked_ = false;
    bool play_popup_on_listening_ = false;  // Flag to play popup sound after state changes to listening
    bool tts_starting_ = false;  // Flag to indicate TTS is about to start, allowing early audio packet reception
    int clock_ticks_ = 0;
    TaskHandle_t activation_task_handle_ = nullptr;
    
    // IO46 按键软件消抖相关
    int64_t last_btn_click_time_ = 0;       // 上次单击事件时间戳（微秒）
    int64_t last_btn_long_press_time_ = 0;  // 上次长按事件时间戳（微秒）
    static constexpr int64_t BTN_DEBOUNCE_US = 300000;  // 按键消抖时间 300ms（微秒）


    // Event handlers
    void HandleStateChangedEvent();
    void HandleToggleChatEvent();
    void HandleStartListeningEvent();
    void HandleStopListeningEvent();
    void HandleLongPressEvent();
    void HandleNetworkConnectedEvent();
    void HandleNetworkDisconnectedEvent();
    void HandleActivationDoneEvent();
    void HandleWakeWordDetectedEvent();
    
    // 触摸片相关事件处理
    void HandleEmotionRestoreEvent();
    void HandleEmotionSadEvent();
    void HandleTouchTimeoutEvent();
    void HandleTouchDetectedEvent();
    void HandleButtonPressedEvent();
    
    // IO46 按键相关事件处理
    void HandleButtonClickEvent();      // 单击：打断或开始聆听
    void HandleButtonLongPressEvent();  // 长按：进入配网或切换网络

    // Activation task (runs in background)
    void ActivationTask();

    // Helper methods
    void CheckAssetsVersion();
    void CheckNewVersion();
    void InitializeProtocol();
    void ShowActivationCode(const std::string& code, const std::string& message);
    void SetListeningMode(ListeningMode mode);
    
    // State change handler called by state machine
    void OnStateChanged(DeviceState old_state, DeviceState new_state);
};


class TaskPriorityReset {
public:
    TaskPriorityReset(BaseType_t priority) {
        original_priority_ = uxTaskPriorityGet(NULL);
        vTaskPrioritySet(NULL, priority);
    }
    ~TaskPriorityReset() {
        vTaskPrioritySet(NULL, original_priority_);
    }

private:
    BaseType_t original_priority_;
};

#endif // _APPLICATION_H_
