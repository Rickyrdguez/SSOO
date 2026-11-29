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
 * @file main_copy.cc
 * @brief Programa principal de copy
 */

#include "copy.h"

/**
 * @brief Muestra el mensaje de error que corresponde a un fallo al procesar
 * los argumentos
 *
 * @param error El error devuelto por parse_arguments()
 */
void print_parse_error(ParseArgsError error) {
    switch (error) {
        case ParseArgsError::unknown_option:
            std::cerr << "copy: error: opción desconocida\n";
            break;
        case ParseArgsError::multiple_compression_options:
            std::cerr << "copy: error: solo se admite una opción de "
                         "compresión\n";
            break;
        case ParseArgsError::missing_arguments:
            std::cerr << "copy: error: se deben indicar los archivos ORIGEN y "
                         "DESTINO\n";
            break;
        case ParseArgsError::too_many_arguments:
            std::cerr << "copy: error: demasiados argumentos\n";
            break;
    }
}

/**
 * @brief Contiene todo el código de la aplicación. Cualquier excepción que se
 * escape de aquí la captura main().
 *
 * @param argc Número de argumentos de la línea de comandos
 * @param argv Argumentos de la línea de comandos
 * @return EXIT_SUCCESS si todo va bien, EXIT_FAILURE si hay algún error
 */
int protected_main(int argc, char* argv[]) {
    auto arguments_result = parse_arguments(argc, argv);
    if (!arguments_result) {
        print_parse_error(arguments_result.error());
        print_usage();
        return EXIT_FAILURE;
    }
    Options options = arguments_result.value();

    // Se busca el compresor antes de empezar, para fallar enseguida
    std::string compression_path;
    if (options.compression != Options::CompressionType::NONE) {
        std::string command = get_compression_command(options.compression);
        auto found_path = find_command(command);
        if (!found_path) {
            std::cerr << "copy: error: " << command << " no está instalado\n";
            return EXIT_FAILURE;
        }
        compression_path = *found_path;
    }

    std::string dest_path = make_dest_path(options.src_path, options);
    if (is_same_file(options.src_path, dest_path)) {
        std::cerr << "copy: ORIGEN y DESTINO son el mismo archivo\n";
        return EXIT_FAILURE;
    }

    // Las señales se bloquean antes de crear ningún hilo
    auto signal_set = block_signals();
    if (!signal_set) {
        std::cerr << "copy: " << signal_set.error().what() << '\n';
        return EXIT_FAILURE;
    }

    std::stop_source copy_stop;
    bool copy_failed = false;

    // El hilo de señales se declara antes: se destruye el último
    std::jthread signal_thread(wait_for_signals, *signal_set, copy_stop);
    {
        std::jthread copy_thread(copy_worker, std::cref(options),
                                 std::cref(dest_path),
                                 std::cref(compression_path),
                                 std::ref(copy_failed), copy_stop.get_token());
    }  // Aquí se espera a que termine la copia

    return copy_failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

/**
 * @brief Función principal. Llama a protected_main() dentro de un try para
 * capturar las excepciones inesperadas.
 */
int main(int argc, char* argv[]) {
    try {
        return protected_main(argc, argv);
    } catch (const std::system_error& e) {
        std::cerr << "copy: error inesperado (" << e.code().value()
                  << "): " << e.what() << '\n';
    } catch (const std::exception& e) {
        std::cerr << "copy: error inesperado: " << e.what() << '\n';
    }
    return EXIT_FAILURE;
}