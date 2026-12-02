#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define DEFAULT_HOST "127.0.0.1"
#define DEFAULT_PORT 6767
#define CMD_SIZE 1024        /* максимум команды (как на сервере) */
#define RECV_SIZE 65536      /* буфер приёма, живёт между вызовами */
#define END_MARKER "END"

/* Буфер приёма: остаток данных после END не теряется между командами */
typedef struct {
    char data[RECV_SIZE];
    size_t len;
} RecvBuf;

/* Надёжная отправка всех данных (MSG_NOSIGNAL - без SIGPIPE при обрыве) */
static int send_all(int sock, const char *buf, size_t len) {
    size_t total = 0;
    while (total < len) {
        ssize_t n = send(sock, buf + total, len - total, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        total += (size_t)n;
    }
    return 0;
}

/* Достаёт одну строку из буфера. Если полной строки ещё нет - докачивает.
   Возвращает 0 - строка получена, -1 - ошибка или соединение закрыто. */
static int read_line(int sock, RecvBuf *rb, char *line, size_t line_size) {
    while (1) {
        char *nl = memchr(rb->data, '\n', rb->len);

        /* Строка без '\n', но буфер уже полон - отдаём как есть */
        if (nl == NULL && rb->len == sizeof(rb->data)) {
            nl = rb->data + rb->len - 1;
        }

        if (nl != NULL) {
            size_t line_len = (size_t)(nl - rb->data);
            size_t copy_len = line_len;

            if (copy_len > 0 && rb->data[copy_len - 1] == '\r') copy_len--;
            if (copy_len >= line_size) copy_len = line_size - 1;

            memcpy(line, rb->data, copy_len);
            line[copy_len] = '\0';

            size_t consumed = line_len + 1;
            if (consumed > rb->len) consumed = rb->len;
            memmove(rb->data, rb->data + consumed, rb->len - consumed);
            rb->len -= consumed;
            return 0;
        }

        ssize_t n = recv(sock, rb->data + rb->len, sizeof(rb->data) - rb->len, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            perror("Ошибка при чтении ответа");
            return -1;
        }
        if (n == 0) {
            printf("\n[Сервер разорвал соединение]\n");
            return -1;
        }
        rb->len += (size_t)n;
    }
}

/* Читает и печатает строки ответа до строки "END" */
static int receive_response(int sock, RecvBuf *rb) {
    char line[RECV_SIZE];

    while (1) {
        if (read_line(sock, rb, line, sizeof(line)) != 0) {
            return -1;
        }
        if (strcmp(line, END_MARKER) == 0) {
            fflush(stdout);
            return 0;
        }
        printf("%s\n", line);
    }
}

/* Подключение с поддержкой IP и имён хостов */
static int connect_to(const char *host, int port) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);

    struct addrinfo hints, *res, *p;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    int rc = getaddrinfo(host, port_str, &hints, &res);
    if (rc != 0) {
        fprintf(stderr, "Неверный адрес сервера: %s\n", gai_strerror(rc));
        return -1;
    }

    int sockfd = -1;
    for (p = res; p != NULL; p = p->ai_next) {
        sockfd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (sockfd < 0) continue;
        if (connect(sockfd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(sockfd);
        sockfd = -1;
    }
    freeaddrinfo(res);

    if (sockfd < 0) {
        perror("Ошибка подключения к серверу");
    }
    return sockfd;
}

int main(int argc, char *argv[]) {
    const char *host = DEFAULT_HOST;
    int port = DEFAULT_PORT;

    if (argc > 1) host = argv[1];
    if (argc > 2) {
        port = atoi(argv[2]);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "Неверный порт: %s\n", argv[2]);
            return EXIT_FAILURE;
        }
    }

    int sockfd = connect_to(host, port);
    if (sockfd < 0) {
        return EXIT_FAILURE;
    }

    RecvBuf *rb = calloc(1, sizeof(RecvBuf));
    if (rb == NULL) {
        fprintf(stderr, "Не хватает памяти\n");
        close(sockfd);
        return EXIT_FAILURE;
    }

    printf("Подключено к серверу %s:%d\n", host, port);
    printf("Введите команды (например: CREATE DB test, OPEN test,\n");
    printf("  INSERTBACK INTO test VALUES (hello;world), SELECT *, SELECT 1).\n");
    printf("Для выхода введите 'exit' или 'quit'.\n");

    char input_cmd[CMD_SIZE];

    while (1) {
        printf("> ");
        fflush(stdout);

        if (fgets(input_cmd, sizeof(input_cmd), stdin) == NULL) {
            break; /* EOF (Ctrl+D) */
        }

        size_t len = strlen(input_cmd);

        /* Строка не влезла в буфер: вычитываем остаток и отклоняем команду */
        if (len > 0 && input_cmd[len - 1] != '\n' && !feof(stdin)) {
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF) { }
            printf("Ошибка: команда слишком длинная (максимум %d символов)\n",
                   CMD_SIZE - 2);
            continue;
        }

        /* Убираем '\n' и '\r' в конце */
        while (len > 0 && (input_cmd[len - 1] == '\n' || input_cmd[len - 1] == '\r')) {
            input_cmd[--len] = '\0';
        }

        if (strcmp(input_cmd, "exit") == 0 || strcmp(input_cmd, "quit") == 0) {
            break;
        }

        if (len == 0) {
            continue;
        }

        /* Отправляем команду с '\n' одним вызовом */
        input_cmd[len] = '\n';
        if (send_all(sockfd, input_cmd, len + 1) != 0) {
            perror("Ошибка отправки команды");
            break;
        }

        if (receive_response(sockfd, rb) != 0) {
            break; /* соединение разорвано */
        }
    }

    free(rb);
    close(sockfd);
    printf("Соединение закрыто.\n");
    return 0;
}