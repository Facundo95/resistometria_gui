#ifndef MEASUREMENT_H
#define MEASUREMENT_H

#include <chrono>
#include <fstream>
#include <string>

struct MeasurementData {
    int n;
    double time;
    double temp;
    double current;
    double voltage;
    double resistance;
    bool valid; // Indicates if the measurement is valid (true) or if there was an error (false)
};

class Measurement {
public:
    Measurement();
    void set_current_amp(double current_amp);
    bool start(const char* filename);
    bool resume();
    void pause();
    void stop();
    MeasurementData nextStep(); // Generates/Reads the next data point
    bool isRunning() const { return active; }
    bool was_last_connection_successful() const { return last_connection_success; }
    const std::string& get_last_status_message() const { return last_status_message; }

private:
    std::ofstream salida;
    bool active;
    int step_count;
    bool hardware_connected;
    bool last_connection_success;
    std::string last_status_message;
    double configured_current_amp;
    double elapsed_time_seconds;
    std::chrono::steady_clock::time_point run_started_at;
    
    bool connect_hardware();
    MeasurementData perform_measurement_cycle();
};

#endif