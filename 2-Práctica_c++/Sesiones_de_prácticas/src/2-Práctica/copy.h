/**
 * Universidad de La Laguna
 * Escuela Superior de Ingeniería y Tecnología
 * Grado en Ingeniería Informática
 * Asignatura: Sistemas Operativos
 * Curso: 2º
 * Autor: Ricardo Jesús Rodríguez Pérez
 * Fecha: 15/11/2026
 */

/**
 * @file copy.h
 * @brief Declaraciones de las funciones del programa copy, que copia el
 * contenido de un archivo ORIGEN en otro DESTINO usando únicamente llamadas al
 * sistema POSIX (open(), read(), write(), stat(), close()).
 * Está prohibido usar std::ifstream, std::ofstream, std::fstream, std::FILE,
 * fopen(), fread(), fwrite(), fclose() y similares.
 */

#ifndef COPY_FILES_H_
#define COPY_FILES_H_

#include <fcntl.h>     // open(), O_RDONLY, O_WRONLY, O_CREAT, O_TRUNC
#include <sys/stat.h>  // stat(), S_ISDIR(), struct stat, mode_t
#include <signal.h>    // sigset_t, pthread_sigmask(), sigtimedwait()
#include <sys/wait.h>  // waitpid(), WIFEXITED(), WEXITSTATUS()
#include <unistd.h>    // read(), write(), close(), pipe(), fork(), execv()

#include <array>         // std::array
#include <cerrno>        // errno, EINTR
#include <cstdlib>       // EXIT_SUCCESS, EXIT_FAILURE
#include <exception>     // std::exception
#include <expected>      // std::expected, std::unexpected
#include <filesystem>    // std::filesystem::path
#include <format>        // std::format
#include <iostream>      // std::cerr
#include <optional>      // std::optional
#include <stop_token>    // std::stop_token, std::stop_source
#include <string>        // std::string
#include <string_view>   // std::string_view
#include <system_error>  // std::system_error, std::system_category()
#include <thread>        // std::jthread
#include <utility>       // std::move()
#include <vector>        // std::vector

// Crea un std::unexpected con el errno actual y un texto de contexto
std::unexpected<std::system_error> system_error_from_errno(std::string context);

// Opciones de la línea de comandos
struct Options {
    enum class CompressionType { NONE, GZIP, BZIP2, XZ };

    CompressionType compression = CompressionType::NONE;
    std::string src_path;
    std::string dest_path;
};

// Errores posibles al procesar la línea de comandos
enum class ParseArgsError {
    unknown_option,
    multiple_compression_options,
    missing_arguments,
    too_many_arguments,
};

// Procesa los argumentos de la línea de comandos
std::expected<Options, ParseArgsError> parse_arguments(int argc, char* argv[]);

// Muestra cómo se usa el programa
void print_usage();

// Envoltorio de getenv(): devuelve std::nullopt si la variable no existe
std::optional<std::string> get_environment_variable(const std::string& name);

// Nombre del comando de compresión (gzip, bzip2 o xz)
std::string get_compression_command(Options::CompressionType compression);

// Busca el comando en los directorios de PATH y devuelve su ruta absoluta
std::optional<std::string> find_command(const std::string& command);

// Extensión del archivo comprimido (.gz, .bz2, .xz o vacía)
std::string get_compression_extension(Options::CompressionType compression);

// Calcula la ruta final de destino (directorio + extensión de compresión)
std::string make_dest_path(const std::string& src_path, const Options& options);

// Comprueba si la ruta es un directorio
bool is_directory(const std::string& path);

// Comprueba si las dos rutas conducen al mismo archivo
bool is_same_file(const std::string& src_path, const std::string& dest_path);

// Copia el contenido de ORIGEN en DESTINO
[[nodiscard]] std::expected<void, std::system_error> copy_file(
    const std::string& src_path, const std::string& dest_path,
    std::stop_token stop_token, mode_t dst_perms = 0644);

// Copia ORIGEN en DESTINO comprimiéndolo con un proceso hijo
[[nodiscard]] std::expected<void, std::system_error> copy_file_compressed(
    const std::string& src_path, const std::string& dest_path,
    const std::string& compression_path, std::stop_token stop_token);

// Bloquea SIGINT, SIGTERM, SIGUSR1 (y SIGPIPE) y devuelve las que se esperan
[[nodiscard]] std::expected<sigset_t, std::system_error> block_signals();

// Función del hilo de señales: espera las señales y cancela la copia
void wait_for_signals(std::stop_token stop_token, sigset_t signal_set,
                      std::stop_source copy_stop);

// Función del hilo de copia: copia (o comprime) y muestra los errores
void copy_worker(const Options& options, const std::string& dest_path,
                 const std::string& compression_path, bool& failed,
                 std::stop_token stop_token);

#endif  // COPY_FILES_H_