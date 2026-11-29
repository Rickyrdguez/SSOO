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
 * @file copy.cc
 * @brief Definiciones de las funciones declaradas en copy.h
 */

#include "copy.h"

namespace {

// Tamaño del búfer de copia: 128 KiB
constexpr size_t kBufferSize = 128 * 1024;

/**
 * @brief Escribe todos los bytes indicados, repitiendo write() si escribe
 * menos de lo pedido
 *
 * @param fd Descriptor del archivo donde escribir
 * @param data Datos a escribir
 * @param size Número de bytes a escribir
 */
[[nodiscard]] std::expected<void, std::system_error> write_all(
    int fd, const char* data, size_t size) {
    size_t total_written = 0;
    while (total_written < size) {
        ssize_t written = write(fd, data + total_written, size - total_written);
        if (written == -1) {
            if (errno == EINTR) continue;  // Interrumpido por una señal
            return system_error_from_errno("error de escritura");
        }
        total_written += static_cast<size_t>(written);
    }
    return {};
}

/**
 * @brief Copia todo el contenido de un descriptor a otro en bloques de 128 KiB.
 * Antes de leer cada bloque comprueba si se ha pedido cancelar la copia.
 *
 * @param src_fd Descriptor de origen (abierto para lectura)
 * @param dest_fd Descriptor de destino (abierto para escritura)
 * @param stop_token Token con el que se comprueba la cancelación
 */
[[nodiscard]] std::expected<void, std::system_error> copy_data(
    int src_fd, int dest_fd, std::stop_token stop_token) {
    std::array<char, kBufferSize> buffer;
    while (true) {
        if (stop_token.stop_requested()) {
            return std::unexpected(std::system_error(
                ECANCELED, std::system_category(), "copia cancelada"));
        }
        ssize_t bytes_read = read(src_fd, buffer.data(), buffer.size());
        if (bytes_read == -1) {
            if (errno == EINTR) continue;  // Interrumpido por una señal
            return system_error_from_errno("error al leer el archivo de origen");
        }
        if (bytes_read == 0) {
            return {};  // Final del archivo
        }
        auto result =
            write_all(dest_fd, buffer.data(), static_cast<size_t>(bytes_read));
        if (!result) {
            return result;
        }
    }
}

/**
 * @brief Abre el archivo de registro en modo añadir: primero en /tmp y, solo si
 * falla, en el directorio HOME
 *
 * @return El descriptor de archivo, o -1 si no se pudo abrir en ninguno de los
 * dos sitios (errno conserva el motivo del fallo)
 */
[[nodiscard]] int open_logfile() {
    constexpr int kFlags = O_WRONLY | O_CREAT | O_APPEND;
    int fd = open("/tmp/copy_logfile", kFlags, 0644);
    if (fd != -1) {
        return fd;
    }
    const char* home = std::getenv("HOME");
    if (home == nullptr) {
        return -1;
    }
    std::string path = std::string{home} + "/copy_logfile";
    return open(path.c_str(), kFlags, 0644);
}

/**
 * @brief Añade al registro una línea con el archivo copiado y su tamaño
 *
 * @param src_path Ruta del archivo de origen
 * @param dest_path Ruta del archivo de destino (ya copiado)
 */
[[nodiscard]] std::expected<void, std::system_error> log_copy(
    const std::string& src_path, const std::string& dest_path) {
    struct stat st;
    if (stat(dest_path.c_str(), &st) == -1) {
        return system_error_from_errno(
            "error al consultar el tamaño del archivo de destino");
    }
    int log_fd = open_logfile();
    if (log_fd == -1) {
        return system_error_from_errno("error al abrir el archivo de registro");
    }
    std::string line = src_path + " -> " + dest_path + " (" +
                       std::to_string(st.st_size) + " bytes)\n";
    auto result = write_all(log_fd, line.data(), line.size());
    close(log_fd);
    return result;
}

/**
 * @brief Código que ejecuta el proceso hijo: conecta la tubería con stdin y el
 * archivo de destino con stdout, y ejecuta el compresor. Nunca vuelve: si algo
 * falla termina con _exit() (125 error propio, 126 EACCES/ENOEXEC, 127 ENOENT).
 *
 * @param pipe_fds Los dos extremos de la tubería
 * @param src_fd Descriptor del archivo de origen (el hijo no lo usa)
 * @param dest_path Ruta del archivo de destino
 * @param compression_path Ruta absoluta del comando de compresión
 */
[[noreturn]] void run_compression_child(const int pipe_fds[2], int src_fd,
                                        const std::string& dest_path,
                                        const std::string& compression_path) {
    close(pipe_fds[1]);
    close(src_fd);
    if (dup2(pipe_fds[0], STDIN_FILENO) == -1) _exit(125);
    close(pipe_fds[0]);

    int dest_fd = open(dest_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (dest_fd == -1) _exit(125);
    if (dup2(dest_fd, STDOUT_FILENO) == -1) _exit(125);
    close(dest_fd);

    sigset_t empty_set;  // El compresor no debe heredar señales bloqueadas
    sigemptyset(&empty_set);
    if (pthread_sigmask(SIG_SETMASK, &empty_set, nullptr) != 0) _exit(125);

    char* args[] = {const_cast<char*>(compression_path.c_str()), nullptr};
    execv(compression_path.c_str(), args);
    if (errno == ENOENT) _exit(127);
    if (errno == EACCES || errno == ENOEXEC) _exit(126);
    _exit(125);
}

/**
 * @brief Traduce a un error el estado con el que terminó el proceso hijo
 *
 * @param status Estado devuelto por waitpid()
 * @param compression_path Ruta del comando de compresión (para el mensaje)
 */
[[nodiscard]] std::expected<void, std::system_error> child_status_to_result(
    int status, const std::string& compression_path) {
    if (!WIFEXITED(status)) {
        return std::unexpected(std::system_error(
            EIO, std::system_category(),
            std::format("El comando '{}' fue terminado por una señal",
                        compression_path)));
    }
    int exit_code = WEXITSTATUS(status);
    if (exit_code == 0) {
        return {};
    }
    if (exit_code == 127) {
        return std::unexpected(std::system_error(
            ENOENT, std::system_category(),
            std::format("No se encontró el comando '{}'", compression_path)));
    }
    if (exit_code == 126) {
        return std::unexpected(std::system_error(
            EACCES, std::system_category(),
            std::format("No se pudo ejecutar el comando '{}'",
                        compression_path)));
    }
    return std::unexpected(std::system_error(
        EIO, std::system_category(),
        std::format("El comando '{}' terminó con el código {}",
                    compression_path, exit_code)));
}

}  // namespace

/**
 * @brief Crea un std::unexpected con el errno actual. Hay que llamarla justo
 * después de que falle la llamada al sistema, antes de hacer cualquier otra.
 *
 * @param context Texto que describe qué se estaba haciendo
 */
std::unexpected<std::system_error> system_error_from_errno(
    std::string context) {
    return std::unexpected(
        std::system_error(errno, std::system_category(), std::move(context)));
}

/**
 * @brief Procesa los argumentos de la línea de comandos: una opción de
 * compresión opcional (-z, -j, -x) y exactamente ORIGEN y DESTINO
 *
 * @param argc Número de argumentos (contando el nombre del programa)
 * @param argv Argumentos introducidos por la línea de comandos
 * @return Las opciones, o el error que explica qué ha ido mal
 */
std::expected<Options, ParseArgsError> parse_arguments(int argc, char* argv[]) {
    std::vector<std::string_view> args(argv + 1, argv + argc);
    Options options;
    std::vector<std::string> paths;

    for (std::string_view arg : args) {
        if (arg == "-z" || arg == "-j" || arg == "-x") {
            if (options.compression != Options::CompressionType::NONE) {
                return std::unexpected(
                    ParseArgsError::multiple_compression_options);
            }
            if (arg == "-z") options.compression = Options::CompressionType::GZIP;
            if (arg == "-j") options.compression = Options::CompressionType::BZIP2;
            if (arg == "-x") options.compression = Options::CompressionType::XZ;
        } else if (arg.starts_with("-")) {
            return std::unexpected(ParseArgsError::unknown_option);
        } else {
            paths.emplace_back(arg);
        }
    }

    if (paths.size() < 2) {
        return std::unexpected(ParseArgsError::missing_arguments);
    }
    if (paths.size() > 2) {
        return std::unexpected(ParseArgsError::too_many_arguments);
    }
    options.src_path = paths[0];
    options.dest_path = paths[1];
    return options;
}

/**
 * @brief Muestra cómo se usa el programa
 */
void print_usage() {
    std::cerr << "uso: copy [-z | -j | -x] ORIGEN DESTINO\n";
}

/**
 * @brief Envoltorio de getenv()
 *
 * @param name Nombre de la variable de entorno
 * @return El valor de la variable, o std::nullopt si no está definida
 */
std::optional<std::string> get_environment_variable(const std::string& name) {
    const char* value = std::getenv(name.c_str());
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::string{value};
}

/**
 * @brief Devuelve el nombre del comando que comprime con el formato indicado
 *
 * @param compression Tipo de compresión
 */
std::string get_compression_command(Options::CompressionType compression) {
    switch (compression) {
        case Options::CompressionType::GZIP:
            return "gzip";
        case Options::CompressionType::BZIP2:
            return "bzip2";
        case Options::CompressionType::XZ:
            return "xz";
        case Options::CompressionType::NONE:
            break;
    }
    return "";
}

/**
 * @brief Busca un comando en los directorios de la variable PATH
 *
 * @param command Nombre del comando (por ejemplo "gzip")
 * @return La ruta absoluta del comando si existe y es ejecutable, o
 * std::nullopt en caso contrario
 */
std::optional<std::string> find_command(const std::string& command) {
    auto path_variable = get_environment_variable("PATH");
    if (!path_variable) {
        return std::nullopt;
    }
    std::string_view paths{*path_variable};
    size_t start = 0;
    while (start <= paths.size()) {
        size_t end = paths.find(':', start);
        if (end == std::string_view::npos) {
            end = paths.size();
        }
        std::string dir{paths.substr(start, end - start)};
        if (!dir.empty()) {
            std::string candidate = dir + "/" + command;
            if (access(candidate.c_str(), X_OK) == 0) {
                return candidate;
            }
        }
        start = end + 1;
    }
    return std::nullopt;
}

/**
 * @brief Devuelve la extensión que corresponde al tipo de compresión
 *
 * @param compression Tipo de compresión
 */
std::string get_compression_extension(Options::CompressionType compression) {
    switch (compression) {
        case Options::CompressionType::GZIP:
            return ".gz";
        case Options::CompressionType::BZIP2:
            return ".bz2";
        case Options::CompressionType::XZ:
            return ".xz";
        case Options::CompressionType::NONE:
            break;
    }
    return "";
}

/**
 * @brief Calcula la ruta final del archivo de destino: si DESTINO es un
 * directorio le añade el nombre del origen, y después añade la extensión de
 * la compresión
 *
 * @param src_path Ruta de origen
 * @param options Opciones del programa
 */
std::string make_dest_path(const std::string& src_path, const Options& options) {
    std::filesystem::path dest{options.dest_path};
    if (is_directory(options.dest_path)) {
        dest /= std::filesystem::path{src_path}.filename();
    }
    return dest.string() + get_compression_extension(options.compression);
}

/**
 * @brief Comprueba si una ruta es un directorio usando stat()
 *
 * @param path Ruta a comprobar
 * @return true si es un directorio, false en cualquier otro caso
 */
bool is_directory(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) == -1) {
        return false;
    }
    return S_ISDIR(st.st_mode);
}

/**
 * @brief Comprueba si dos rutas conducen al mismo archivo comparando el
 * dispositivo (st_dev) y el inodo (st_ino)
 *
 * @param src_path Ruta de origen
 * @param dest_path Ruta de destino
 * @return true si son el mismo archivo, false en caso contrario (o si alguno
 * no existe)
 */
bool is_same_file(const std::string& src_path, const std::string& dest_path) {
    struct stat src_st;
    struct stat dest_st;
    if (stat(src_path.c_str(), &src_st) == -1 ||
        stat(dest_path.c_str(), &dest_st) == -1) {
        return false;
    }
    return src_st.st_dev == dest_st.st_dev && src_st.st_ino == dest_st.st_ino;
}

/**
 * @brief Copia el contenido del archivo de origen en el de destino. Cierra
 * siempre los dos descriptores, tanto si la copia va bien como si falla.
 *
 * @param src_path Ruta del archivo de origen
 * @param dest_path Ruta del archivo de destino
 * @param stop_token Token con el que se comprueba la cancelación
 * @param dst_perms Permisos si hay que crear el archivo de destino
 */
std::expected<void, std::system_error> copy_file(const std::string& src_path,
                                                 const std::string& dest_path,
                                                 std::stop_token stop_token,
                                                 mode_t dst_perms) {
    int src_fd = open(src_path.c_str(), O_RDONLY);
    if (src_fd == -1) {
        return system_error_from_errno("error al abrir el archivo de origen");
    }

    int dest_fd =
        open(dest_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, dst_perms);
    if (dest_fd == -1) {
        auto error = system_error_from_errno("error al abrir el archivo de destino");
        close(src_fd);
        return error;
    }

    auto result = copy_data(src_fd, dest_fd, stop_token);
    close(src_fd);
    if (close(dest_fd) == -1 && result) {
        return system_error_from_errno("error al cerrar el archivo de destino");
    }
    if (!result) {
        return result;
    }
    return log_copy(src_path, dest_path);
}

/**
 * @brief Copia el archivo de origen comprimiéndolo: crea una tubería y un hijo
 * que ejecuta el compresor leyendo de la tubería y escribiendo en el destino.
 * Siempre cierra los descriptores y espera por el hijo si lo ha creado.
 *
 * @param src_path Ruta del archivo de origen
 * @param dest_path Ruta del archivo de destino (ya con la extensión)
 * @param compression_path Ruta absoluta del comando de compresión
 * @param stop_token Token con el que se comprueba la cancelación
 */
std::expected<void, std::system_error> copy_file_compressed(
    const std::string& src_path, const std::string& dest_path,
    const std::string& compression_path, std::stop_token stop_token) {
    int src_fd = open(src_path.c_str(), O_RDONLY);
    if (src_fd == -1) {
        return system_error_from_errno("error al abrir el archivo de origen");
    }

    int pipe_fds[2];
    if (pipe(pipe_fds) == -1) {
        auto error = system_error_from_errno("error al crear la tubería");
        close(src_fd);
        return error;
    }

    pid_t pid = fork();
    if (pid == -1) {
        auto error = system_error_from_errno("error al crear el proceso hijo");
        close(src_fd);
        close(pipe_fds[0]);
        close(pipe_fds[1]);
        return error;
    }
    if (pid == 0) {
        run_compression_child(pipe_fds, src_fd, dest_path, compression_path);
    }

    close(pipe_fds[0]);
    auto result = copy_data(src_fd, pipe_fds[1], stop_token);
    close(src_fd);
    close(pipe_fds[1]);  // El compresor recibe EOF y termina

    int status = 0;
    while (waitpid(pid, &status, 0) == -1) {
        if (errno != EINTR) {
            return system_error_from_errno(
                "error al esperar al proceso de compresión");
        }
    }
    if (!result && result.error().code() == std::errc::operation_canceled) {
        return result;  // Cancelada
    }
    // Si el hijo falló, su error explica mejor lo ocurrido que el EPIPE
    auto child_result = child_status_to_result(status, compression_path);
    if (!child_result) {
        return child_result;
    }
    return result;
}

/**
 * @brief Bloquea SIGINT, SIGTERM y SIGUSR1 en el hilo actual (y por tanto en
 * los hilos que cree después). También bloquea SIGPIPE, pero esa no se
 * devuelve porque no hay que esperarla: write() ya informa con EPIPE.
 *
 * @return El conjunto de señales que hay que esperar con sigtimedwait()
 */
std::expected<sigset_t, std::system_error> block_signals() {
    sigset_t signal_set;
    sigemptyset(&signal_set);
    sigaddset(&signal_set, SIGINT);
    sigaddset(&signal_set, SIGTERM);
    sigaddset(&signal_set, SIGUSR1);

    sigset_t blocked_set = signal_set;
    sigaddset(&blocked_set, SIGPIPE);

    // pthread_sigmask() devuelve el error, no usa errno
    int error = pthread_sigmask(SIG_BLOCK, &blocked_set, nullptr);
    if (error != 0) {
        return std::unexpected(std::system_error(
            error, std::system_category(), "error al bloquear las señales"));
    }
    return signal_set;
}

/**
 * @brief Función del hilo de señales: espera las señales con sigtimedwait()
 * hasta que se pida su parada. SIGINT y SIGTERM cancelan la copia.
 *
 * @param stop_token Token del propio std::jthread: pide que el hilo termine
 * @param signal_set Señales que hay que esperar
 * @param copy_stop Fuente de parada con la que se cancela la copia
 */
void wait_for_signals(std::stop_token stop_token, sigset_t signal_set,
                      std::stop_source copy_stop) {
    try {
        constexpr timespec kTimeout{0, 100'000'000};  // 100 ms
        while (!stop_token.stop_requested()) {
            int signal_number = sigtimedwait(&signal_set, nullptr, &kTimeout);
            if (signal_number == SIGINT || signal_number == SIGTERM) {
                copy_stop.request_stop();
            } else if (signal_number == -1 && errno != EAGAIN &&
                       errno != EINTR) {
                std::cerr << std::format(
                    "copy: error al esperar las señales: {}\n",
                    std::system_category().message(errno));
                return;
            }
        }
    } catch (const std::exception& e) {
        std::cerr << std::format("copy: error inesperado: {}\n", e.what());
    }
}

/**
 * @brief Función del hilo de copia: copia (o comprime) el archivo y muestra el
 * error si lo hay. Ninguna excepción puede escapar de aquí.
 *
 * @param options Opciones del programa
 * @param dest_path Ruta final del archivo de destino
 * @param compression_path Ruta del compresor (vacía si no hay compresión)
 * @param failed Se pone a true si la copia falla o se cancela
 * @param stop_token Token con el que se comprueba la cancelación
 */
void copy_worker(const Options& options, const std::string& dest_path,
                 const std::string& compression_path, bool& failed,
                 std::stop_token stop_token) {
    try {
        std::expected<void, std::system_error> result;
        if (options.compression == Options::CompressionType::NONE) {
            result = copy_file(options.src_path, dest_path, stop_token);
        } else {
            result = copy_file_compressed(options.src_path, dest_path,
                                          compression_path, stop_token);
        }
        if (!result) {
            failed = true;
            if (result.error().code() == std::errc::operation_canceled) {
                std::cerr << "copy: copia cancelada\n";
            } else {
                std::cerr << std::format("copy: {}\n", result.error().what());
            }
        }
    } catch (const std::exception& e) {
        failed = true;
        std::cerr << std::format("copy: error inesperado: {}\n", e.what());
    } catch (...) {
        failed = true;
        std::cerr << "copy: error inesperado\n";
    }
}