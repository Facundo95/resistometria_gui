#include "measurement.h"
#include <cmath>
#include <iostream>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <iomanip>
#include <locale>
#include <stdexcept>

#ifdef ENABLE_IEEE_HARDWARE
#include "IEEE-C.H"
#endif

namespace {
constexpr double kMaxCurrentAmp = 0.1;
constexpr int kOutputDecimalPlaces = 6;

bool is_current_within_safe_limit(double current_amp) {
    return std::isfinite(current_amp) && current_amp > 0.0 && current_amp <= kMaxCurrentAmp;
}

#ifdef ENABLE_IEEE_HARDWARE
const char* gpib_device_name(int addr) {
    switch (addr) {
        case 7: return "nanovoltimetro";
        case 12: return "fuente de corriente";
        case 16: return "multimetro";
        default: return "equipo GPIB";
    }
}

std::string gpib_device_label(int addr) {
    return std::string(gpib_device_name(addr)) + " (addr=" + std::to_string(addr) + ")";
}

const char* gpib_status_description(long status, bool sending) {
    if (status == 2) {
        return sending
            ? "el controlador GPIB no estaba configurado como emisor"
            : "el controlador GPIB no estaba configurado como receptor";
    }
    if (status == 8) {
        return sending
            ? "tiempo de espera agotado o ningun equipo escuchando"
            : "tiempo de espera agotado esperando la respuesta del equipo";
    }
    return "tipo de error GPIB no reconocido";
}
#endif
}

static constexpr bool DEBUG_FAKE_DATA = false; // Set to true to enable synthetic data generation without hardware

static MeasurementData generate_fake_data(int step, double time, double current_amp) {
    MeasurementData d;
    d.n       = step;
    d.time    = time;
 
    // Temperature: starts at 20 °C, drifts up slowly with small noise
    d.temp = 20.0
           + 0.002 * time                                        // slow drift
           + 0.05  * std::sin(time * 0.3)                        // slow oscillation
           + 0.01  * ((std::rand() % 100) / 100.0 - 0.5);       // ±0.005 °C noise
 
    // Voltage is represented as elapsed time in synthetic output.
    d.current  = current_amp * 1e3;                              // A → mA
    d.voltage  = time * 1000;//
    d.resistance = std::fabs(d.voltage / d.current);             // Ohm
 
    return d;
}

Measurement::Measurement()
    : active(false), step_count(1), hardware_connected(false), last_connection_success(false),
      configured_current_amp(kMaxCurrentAmp), elapsed_time_seconds(0.0) {}

void Measurement::set_current_amp(double current_amp) {
    if (current_amp < 0.0) current_amp = -current_amp;
    configured_current_amp = (current_amp > 0.0) ? current_amp : kMaxCurrentAmp;
}

bool Measurement::connect_hardware() {
    if (!is_current_within_safe_limit(configured_current_amp)) {
        last_status_message = "La corriente debe ser mayor que 0 A y no superar 0.1 A (100 mA).";
        return false;
    }

    if (DEBUG_FAKE_DATA) {
        last_status_message = "DEBUG: modo simulado activo, datos sinteticos generados.";
        std::cout << last_status_message << "\n";
        return true;
    }

#ifdef ENABLE_IEEE_HARDWARE
    long int status = 0;

    int tipo_de_interface = gpib_board_present();
    std::cout << "Tipo de KM-488 = " << tipo_de_interface << "\n";
    if (tipo_de_interface == 0) {
        last_status_message = "No se detecto la interfaz GPIB KM-488. Prueba conectar los equipos y reiniciar la computadora.";
        std::cerr << last_status_message << "\n";
        return false;
    }

    initialize(21, 0);

    if (!listener_present(7)) {
        last_status_message = "Nanovoltimetro (addr 7) no conectado.";
        std::cerr << last_status_message << "\n";
        return false;
    }
    if (!listener_present(12)) {
        last_status_message = "Fuente de corriente (addr 12) no conectada.";
        std::cerr << last_status_message << "\n";
        return false;
    }
    if (!listener_present(16)) {
        last_status_message = "Multimetro (addr 16) no conectado.";
        std::cerr << last_status_message << "\n";
        return false;
    }

    send(7, "*RST", &status);
    send(12, "*RST", &status);
    send(16, "*RST", &status);

    send(7, "SENS:FUNC 'VOLT'", &status);
    send(16, ":SENS:FUNC 'TEMP'", &status);
    send(16, ":SENS:TEMP:TC:TYPE k", &status);
    send(16, ":SENS:TEMP:TC:RJUN:RSEL SIM", &status);
    send(16, ":SENS:TEMP:TC:RJUN:SIM 0", &status);
    send(12, "outp on", &status);

    last_status_message = "Dispositivos conectados correctamente.";

    return true;
#else
    last_status_message = "Modo simulado activo (ENABLE_IEEE_HARDWARE no definido).";
    std::cout << last_status_message << "\n";
    return true;
#endif
}

bool Measurement::start(const char* filename) {
    last_connection_success = false;

    if (!is_current_within_safe_limit(configured_current_amp)) {
        last_status_message = "La corriente debe ser mayor que 0 A y no superar 0.1 A (100 mA).";
        return false;
    }

    if (!hardware_connected) {
        hardware_connected = connect_hardware();
        last_connection_success = hardware_connected;
        if (!hardware_connected) return false;
    } else {
        last_connection_success = true;
        if (last_status_message.empty()) {
            last_status_message = "Dispositivos conectados correctamente.";
        }
    }

    if (salida.is_open()) salida.close();
    salida.clear(); // Clear any error flags before opening a new file
    salida.open(filename);

    if (!salida.is_open()) {
        last_status_message = "No se pudo abrir el archivo de salida: " + std::string(filename);
        return false;
    }

    salida.imbue(std::locale::classic());
    salida << std::scientific << std::setprecision(kOutputDecimalPlaces);
        
    salida << "N,time(s),temp(ºC),current(mA),voltage(mV),resistance(Ohms)\n";
    salida.flush();
    if (!salida.good()) {
        last_status_message = "Error al escribir en el archivo de salida: " + std::string(filename);
        salida.close();
        return false;
    }
    
    active = true;
    step_count = 1;
    elapsed_time_seconds = 0.0;
    run_started_at = std::chrono::steady_clock::now();
    return true;
    

    last_status_message = "No se pudo abrir el archivo de salida.";
    return false;
}

bool Measurement::resume() {
    if (!hardware_connected) {
        hardware_connected = connect_hardware();
        last_connection_success = hardware_connected;
        if (!hardware_connected) {
            last_status_message = "No se pudo conectar el hardware.";
            return false;
        }
    }

    if (!salida.is_open()) {
        last_status_message = "No hay un archivo de salida abierto para continuar.";
        return false;
    }

    active = true;
    run_started_at = std::chrono::steady_clock::now();
    last_connection_success = true;
    return true;
}

void Measurement::pause() {
    if (active) {
        elapsed_time_seconds += std::chrono::duration<double>(
            std::chrono::steady_clock::now() - run_started_at).count();
    }
    active = false;
}

void Measurement::stop() {
    active = false;
    hardware_connected = false;

    if (!DEBUG_FAKE_DATA) {
        #ifdef ENABLE_IEEE_HARDWARE
            long int status = 0;
            send(12, "sour:clear:imm", &status);
        #endif
    }

    if (salida.is_open()) salida.close();
}

MeasurementData Measurement::perform_measurement_cycle() {
    MeasurementData d;
    d.n = step_count++;

    if (!is_current_within_safe_limit(configured_current_amp)) {
        last_status_message = "La corriente debe ser mayor que 0 A y no superar 0.1 A (100 mA).";
        active = false;
        throw std::runtime_error(last_status_message);
    }

    d.current = configured_current_amp * 1e3;

    if (DEBUG_FAKE_DATA) {
        d.time = elapsed_time_seconds + std::chrono::duration<double>(
            std::chrono::steady_clock::now() - run_started_at).count();
        return generate_fake_data(d.n, d.time, configured_current_amp);
    }

#ifdef ENABLE_IEEE_HARDWARE
    // Devuelve true si la lectura fue valida
    auto read_value = [&](int addr, double &out) -> bool {
        char buffer[64] = {0};
        int len = 0;
        long int status = 0;
        enter(buffer, sizeof(buffer), &len, addr, &status);
        if (status != 0) {
            last_status_message = "Error al recibir datos de " + gpib_device_label(addr) +
                ": " + gpib_status_description(status, false) +
                " (longitud recibida: " + std::to_string(len) + ").";
            std::cerr << last_status_message << "\n";
            return false;
        }
        if (len <= 0 || len >= static_cast<int>(sizeof(buffer))) {
            last_status_message = "Respuesta de " + gpib_device_label(addr) +
                (len <= 0 ? " vacia." : " demasiado larga.");
            std::cerr << last_status_message << "\n";
            return false;
        }
        buffer[len] = '\0';
        char *end = NULL;
        out = std::strtod(buffer, &end);
        if (end == buffer) {
            last_status_message = "Respuesta no numerica de " + gpib_device_label(addr) +
                ": '" + buffer + "'.";
            std::cerr << last_status_message << "\n";
            return false;
        }
        return true;
    };

    auto send_command = [&](int addr, const char* cmd) -> bool {
        long int status = 0;
        send(addr, (char*)cmd, &status);
        if (status != 0) {
            last_status_message = "Error al enviar comando a " + gpib_device_label(addr) +
                ": " + gpib_status_description(status, true) +
                ". Comando: '" + cmd + "'.";
            std::cerr << last_status_message << "\n";
            return false;
        }
        return true;
    };

    bool ok = true;
    double v_pos = 0.0, v_neg = 0.0, t_pos = 0.0, t_neg = 0.0;
    char order[64];

    std::snprintf(order, sizeof(order), "sour:curr:ampl %.9g", configured_current_amp);
    ok = ok && send_command(12, order);
    ok = ok && send_command(7, "sens:chan 1; :read?");
    ok = ok && send_command(16, ":read?");
    ok = ok && read_value(7, v_pos);
    ok = ok && read_value(16, t_pos);

    std::snprintf(order, sizeof(order), "sour:curr:ampl %.9g", -configured_current_amp);
    ok = ok && send_command(12, order);
    ok = ok && send_command(7, "sens:chan 1; :read?");
    ok = ok && send_command(16, ":read?");
    ok = ok && read_value(7, v_neg);
    ok = ok && read_value(16, t_neg);

    d.valid = ok;
    if (ok) {
        d.temp = t_neg;
        d.voltage = (v_neg - v_pos) / 2.0;
        d.resistance = (configured_current_amp != 0.0)
            ? std::fabs(d.voltage / configured_current_amp) : 0.0;
    } else {
        d.temp = d.voltage = d.resistance = std::nan("");
    }
#endif

    d.time = elapsed_time_seconds + std::chrono::duration<double>(
        std::chrono::steady_clock::now() - run_started_at).count();
    return d;
}

MeasurementData Measurement::nextStep() {
    MeasurementData d = perform_measurement_cycle();

    if (salida.is_open()) {
        salida << d.n << "," << d.time << "," << d.temp << "," 
               << d.current << "," << d.voltage << "," << d.resistance << "\n";
        salida.flush();
        if (!salida.good()) {
            last_status_message = "Error al escribir en el archivo de salida.";
            std::cerr << last_status_message << "\n";
        }
    }
    return d;
}