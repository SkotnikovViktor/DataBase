#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>



#define PORT 6767
#define BUF_SIZE 4096
#define LINE_SIZE 2048
#define NAME_SIZE 128



typedef struct { 
    long key; // Номер записи в базе
    off_t off; // Смещение в байтах относительно начала файла
    int active; // Статус записи активна\удалена или пуста
} StruIndex; // Структура индексной таблицы





typedef struct {
    int fd; // Файловый дескриптор отркытого текстого файла БД
    int open; // флаг состояние открыта или нет
    char name[NAME_SIZE]; // имя текущей базы данных 
    StruIndex *recs; // указатель на динамический массив записей индекса в куче
    size_t count_d; 
    size_t cap; // выделенная вместоимсть, когда count_d достигает cap проихсодит увеличение через realloc
} DB; // Структура описывающая состояние базы данных в оперативной памяти




char *delete_space(char *s) { // Функция для удаления пробелов спереди и сзади, возвращает указатель на начало обработанной строки
    
    while (*s && isspace((unsigned char)*s)) { // Первая проверка нужна для того чтобы не выйти за граница, а вторая что пробел
        s++; // сдвигаем
    }


    size_t n = strlen(s); // перерасчёт длины строки после первого цикла
    while (n > 0 && isspace((unsigned char)s[n - 1])) { // пока длина строки больше нуля И конец является пробелом
        s[--n] = '\0'; // вместо найденного пробела ставим нуль терминатор 
    }

    return s;
}




int check_on_empty(const char *s) { // проверка явялется ли строка пустой или нет
    for (; *s; s++) { // цикл работает пока не будет равен \0 
        if (!isspace((unsigned char)*s)) { // если встречается хотя бы один не пробельный символ то строка не псутая 
            return 0;
        }
    }

    return 1;

}




int valid_name(const char *s) { // проверяет подохит ли s для имени Бд
    
    if (!s || !*s) { // не подходит если передан нулевой указатель или пустая строка или длина строки больше чем задано
        return 0;
    }


    for (size_t i = 0; s[i]; i++) { // пробегаем по строке

        unsigned char c = (unsigned char)s[i]; 
        if (!isalnum(c) && c != '_') { // isalnum проверяет латинские буквы или нет И символ не равен нижнему подчеркиванию
            return 0;
        }
    }

    return 1;


}






int integer_or_not(const char *s, long *out) { // функция проверяет что в строке находится положительное число принимает строку s и указатель out

    while (*s && isspace((unsigned char)*s)) { // проверка не до шли ли мы до конца строки и пропускаем пробельные символы
        s++;


    }

    if (!*s) { // проверка на то пустая ли строчка, истино если *s равно \0
        return -1;
    }


    errno = 0; // сбрасываем глобальну переменную ошибок
    char *end; // создаём указатель для записи остановки strtol
    long v = strtol(s, &end, 10); // s- откуда читаем, end - адрес указателя кудда функция запишет позицию остановки

    while (*end && isspace((unsigned char)*end)) { // Проверяем есть ли пробелы
        end++;
    }


    if (errno != 0 || end == s || v <= 0 || *end != '\0') { // проверка произошла ли ошибка в errno, end = s не продвинулся значит не число, v<=0 значит число меньше нуля или равно
        // *end!=\0 после числа остались какие то другие нечисловые символы
        return -1;
    }

    *out = v; // Сохраняем число
    return 0;
}




int write_all(int fd, void *buf, size_t len) { // функция гарантирует что все байты из буфера будут записаны в файлвый дескриптор 
    char *p = (char *)buf; // приводим void к char чтобы сдвигать 

    while (len > 0) {  

        ssize_t w = write(fd, p, len); // запись через системеый вызов 

        if (w < 0) {


            if (errno == EINTR) {
                continue;
            }

            return -1;

        }
        
        p += w;
        len -= (size_t)w;
    }
    return 0;
}



static int send_msg(int fd, const char *msg) {
    char b[LINE_SIZE + 64];
    int n = snprintf(b, sizeof(b), "%s\n", msg);
    if (n < 0) return -1;
    return write_all(fd, b, (size_t)n);
}

static StruIndex *find_rec(DB *db, long key) {
    for (size_t i = 0; i < db->count_d; i++) {
        if (db->recs[i].key == key) return &db->recs[i];
    }
    return NULL;
}

static int set_rec(DB *db, long key, off_t off, int active) {
    StruIndex *r = find_rec(db, key);
    if (r) {
        r->off = off;
        r->active = active;
        return 0;
    }

    if (db->count_d == db->cap) {
        size_t cap = db->cap ? db->cap * 2 : 32;
        StruIndex *p = realloc(db->recs, cap * sizeof(StruIndex));
        if (!p) return -1;
        db->recs = p;
        db->cap = cap;
    }

    db->recs[db->count_d++] = (StruIndex){key, off, active ? 1 : 0};
    return 0;
}

/* Переписываем заголовок-индекс в начале файла и сдвигаем смещения данных */
static int sync_file(DB *db) {
    off_t end = lseek(db->fd, 0, SEEK_END);
    if (end < 0) return -1;

    off_t min_off = end;
    for (size_t i = 0; i < db->count_d; i++) {
        if (db->recs[i].off < min_off) min_off = db->recs[i].off;
    }

    size_t dsz = (end > min_off) ? (size_t)(end - min_off) : 0;
    char *data = NULL;
    if (dsz > 0) {
        data = malloc(dsz);
        if (!data) return -1;
        if (lseek(db->fd, min_off, SEEK_SET) < 0) {
            free(data);
            return -1;
        }
        size_t got = 0;
        while (got < dsz) {
            ssize_t r = read(db->fd, data + got, dsz - got);
            if (r < 0) {
                if (errno == EINTR) continue;
                free(data);
                return -1;
            }
            if (r == 0) break;
            got += (size_t)r;
        }
        dsz = got;
    }

    char *hdr = malloc(db->count_d * 64 + 32);
    if (!hdr) {
        free(data);
        return -1;
    }

    size_t hlen = 0;
    for (size_t i = 0; i < db->count_d; i++) {
        hlen += (size_t)snprintf(hdr + hlen, 64, "%ld:%lld:%d\n",
                                db->recs[i].key, (long long)db->recs[i].off, db->recs[i].active);
    }
    hlen += (size_t)snprintf(hdr + hlen, 16, "---\n");

    off_t delta = (off_t)hlen - min_off;
    for (size_t i = 0; i < db->count_d; i++) {
        db->recs[i].off += delta;
    }

    hlen = 0;
    for (size_t i = 0; i < db->count_d; i++) {
        hlen += (size_t)snprintf(hdr + hlen, 64, "%ld:%lld:%d\n",
                                db->recs[i].key, (long long)db->recs[i].off, db->recs[i].active);
    }
    hlen += (size_t)snprintf(hdr + hlen, 16, "---\n");

    int ok = (lseek(db->fd, 0, SEEK_SET) == 0 &&
              ftruncate(db->fd, 0) == 0 &&
              write_all(db->fd, hdr, hlen) == 0 &&
              (dsz == 0 || write_all(db->fd, data, dsz) == 0));

    free(hdr);
    free(data);
    return ok ? 0 : -1;
}

static int read_line_at(int fd, off_t off, char *out, size_t sz) {
    if (lseek(fd, off, SEEK_SET) < 0) return -1;

    size_t i = 0;
    while (i + 1 < sz) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0 || c == '\n') break;
        out[i++] = c;
    }
    if (i > 0 && out[i - 1] == '\r') i--;
    out[i] = '\0';
    return 0;
}

static int load_hdr(DB *db) {
    off_t end = lseek(db->fd, 0, SEEK_END);
    if (end < 0) return -1;
    if (end == 0) return sync_file(db);
    if (lseek(db->fd, 0, SEEK_SET) < 0) return -1;

    char line[LINE_SIZE];
    size_t len = 0;
    int sep = 0;

    while (1) {
        char c;
        ssize_t r = read(db->fd, &c, 1);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0 || c == '\n') {
            line[len] = '\0';
            if (len > 0 && line[len - 1] == '\r') line[--len] = '\0';
            char *t = delete_space(line);
            if (strcmp(t, "---") == 0) {
                sep = 1;
                break;
            }
            long k;
            long long o;
            int a;
            if (*t && sscanf(t, "%ld:%lld:%d", &k, &o, &a) == 3) {
                set_rec(db, k, (off_t)o, a);
            }
            len = 0;
            if (r == 0) break;
        } else if (len + 1 < sizeof(line)) {
            line[len++] = c;
        }
    }
    return sep ? 0 : -1;
}

static int open_db(DB *db, const char *name, int excl, char *err, size_t esz) {
    if (!valid_name(name)) {
        snprintf(err, esz, "ERR Некорректное имя БД");
        return -1;
    }

    char path[NAME_SIZE + 8];
    snprintf(path, sizeof(path), "%s.txt", name);

    int flags = excl ? (O_RDWR | O_CREAT | O_EXCL) : O_RDWR;
    int fd = open(path, flags, 0644);
    if (fd < 0) {
        snprintf(err, esz, "ERR %s", strerror(errno));
        return -1;
    }

    if (db->fd >= 0) close(db->fd);
    free(db->recs);
    memset(db, 0, sizeof(*db));

    db->fd = fd;
    db->open = 1;
    snprintf(db->name, sizeof(db->name), "%s", name);

    if (load_hdr(db) != 0) {
        close(db->fd);
        db->fd = -1;
        db->open = 0;
        snprintf(err, esz, "ERR Ошибка чтения файла БД");
        return -1;
    }
    return 0;
}

static int parse_vals(const char *s, char *out, size_t sz, char **tail) {
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s++ != '(') return -1;

    const char *rparen = strchr(s, ')');
    if (!rparen || (size_t)(rparen - s) >= LINE_SIZE) return -1;

    char tmp[LINE_SIZE];
    size_t tlen = (size_t)(rparen - s);
    memcpy(tmp, s, tlen);
    tmp[tlen] = '\0';

    out[0] = '\0';
    int first = 1;
    for (char *cur = tmp;;) {
        char *sc = strchr(cur, ';');
        if (sc) *sc = '\0';
        char *f = delete_space(cur);
        if (!*f) return -1;

        if (strlen(out) + strlen(f) + (first ? 0 : 1) >= sz) return -1;
        if (!first) strcat(out, ";");
        strcat(out, f);
        first = 0;

        if (!sc) break;
        cur = sc + 1;
    }

    *tail = (char *)(rparen + 1);
    return 0;
}

static int append_rec(DB *db, const char *val, long *out_key) {
    off_t off = lseek(db->fd, 0, SEEK_END);
    char line[LINE_SIZE];
    int n = snprintf(line, sizeof(line), "%s\n", val);
    if (off < 0 || n < 0 || write_all(db->fd, line, (size_t)n) != 0) return -1;

    long key = (long)(db->count_d + 1);
    if (set_rec(db, key, off, check_on_empty(val) ? 0 : 1) != 0 || sync_file(db) != 0) return -1;

    *out_key = key;
    return 0;
}

static int take_dbname(const char *start, const char *kw, char *out, size_t sz) {
    if (!kw || kw <= start) return -1;
    size_t len = (size_t)(kw - start);
    if (len >= sz) return -1;
    memcpy(out, start, len);
    out[len] = '\0';
    char *t = delete_space(out);
    if (t != out) memmove(out, t, strlen(t) + 1);
    return *out ? 0 : -1;
}

static int handle_cmd(DB *db, int cfd, char *raw) {
    char *cmd = delete_space(raw);
    while (*cmd) {
        size_t n = strlen(cmd);
        if (cmd[n - 1] != ';') break;
        cmd[n - 1] = '\0';
        cmd = delete_space(cmd);
    }
    if (!*cmd) return 0;

    char err[256];
    char ok[256];

    if (strncmp(cmd, "CREATE DB ", 10) == 0) {
        if (open_db(db, delete_space(cmd + 10), 1, err, sizeof(err)) != 0) return send_msg(cfd, err);
        snprintf(ok, sizeof(ok), "OK DB created and opened: %s", db->name);
        return send_msg(cfd, ok);
    }

    if (strncmp(cmd, "OPEN ", 5) == 0) {
        if (open_db(db, delete_space(cmd + 5), 0, err, sizeof(err)) != 0) return send_msg(cfd, err);
        snprintf(ok, sizeof(ok), "OK DB opened: %s (records=%zu)", db->name, db->count_d);
        return send_msg(cfd, ok);
    }

    if (!db->open) return send_msg(cfd, "ERR Нет открытой БД");

    if (strncmp(cmd, "SELECT", 6) == 0 && (!cmd[6] || isspace((unsigned char)cmd[6]))) {
        char *arg = delete_space(cmd + 6);
        if (strcmp(arg, "*") == 0) {
            send_msg(cfd, "OK LIST BEGIN");
            for (size_t i = 0; i < db->count_d; i++) {
                if (!db->recs[i].active) continue;
                char line[LINE_SIZE];
                if (read_line_at(db->fd, db->recs[i].off, line, sizeof(line)) == 0 && !check_on_empty(line)) {
                    char row[LINE_SIZE + 64];
                    snprintf(row, sizeof(row), "%ld: %s", db->recs[i].key, delete_space(line));
                    send_msg(cfd, row);
                }
            }
            return send_msg(cfd, "OK LIST END");
        }

        long key;
        if (integer_or_not(arg, &key) != 0) return send_msg(cfd, "ERR Некорректный SELECT");

        StruIndex *r = find_rec(db, key);
        char line[LINE_SIZE];
        if (!r || !r->active || read_line_at(db->fd, r->off, line, sizeof(line)) != 0 || check_on_empty(line)) {
            return send_msg(cfd, "ERR Запись не найдена");
        }

        snprintf(ok, sizeof(ok), "OK %ld: %s", r->key, delete_space(line));
        return send_msg(cfd, ok);
    }

    if (strncmp(cmd, "INSERTBACK INTO ", 16) == 0) {
        char *p = cmd + 16;
        char *vk = strstr(p, "VALUES");
        char target[NAME_SIZE];
        if (take_dbname(p, vk, target, sizeof(target)) != 0) return send_msg(cfd, "ERR Синтаксис INSERTBACK");
        if (strcmp(target, db->name) != 0) return send_msg(cfd, "ERR Неверная БД");

        char norm[LINE_SIZE];
        char *tail = NULL;
        if (parse_vals(vk + 6, norm, sizeof(norm), &tail) != 0 || *delete_space(tail) != '\0') {
            return send_msg(cfd, "ERR VALUES");
        }

        long key;
        if (append_rec(db, norm, &key) != 0) return send_msg(cfd, "ERR Запись");

        snprintf(ok, sizeof(ok), "OK INSERTED key=%ld", key);
        return send_msg(cfd, ok);
    }

    if (strncmp(cmd, "INSERT INTO ", 12) == 0) {
        char *p = cmd + 12;
        char *vk = strstr(p, "VALUES");
        char target[NAME_SIZE];
        if (take_dbname(p, vk, target, sizeof(target)) != 0) return send_msg(cfd, "ERR Синтаксис INSERT");
        if (strcmp(target, db->name) != 0) return send_msg(cfd, "ERR Неверная БД");

        char norm[LINE_SIZE];
        char *tail = NULL;
        if (parse_vals(vk + 6, norm, sizeof(norm), &tail) != 0) return send_msg(cfd, "ERR VALUES");

        tail = delete_space(tail);
        long pos;
        if (strncmp(tail, "ON", 2) != 0 || integer_or_not(tail + 2, &pos) != 0) {
            return send_msg(cfd, "ERR ON <pos>");
        }

        long dummy;
        while ((long)db->count_d < pos - 1) {
            if (append_rec(db, "", &dummy) != 0) return send_msg(cfd, "ERR Расширение");
        }

        StruIndex *r = find_rec(db, pos);
        if (!r) {
            if (append_rec(db, norm, &dummy) != 0) return send_msg(cfd, "ERR Вставка");
        } else {
            char old[LINE_SIZE];
            if (read_line_at(db->fd, r->off, old, sizeof(old)) != 0) return send_msg(cfd, "ERR Чтение");

            size_t nlen = strlen(norm);
            size_t olen = strlen(old);
            if (nlen <= olen) {
                char pad[LINE_SIZE];
                memcpy(pad, norm, nlen);
                memset(pad + nlen, ' ', olen - nlen);
                pad[olen] = '\n';

                if (lseek(db->fd, r->off, SEEK_SET) < 0 ||
                    write_all(db->fd, pad, olen + 1) != 0 ||
                    set_rec(db, pos, r->off, 1) != 0 ||
                    sync_file(db) != 0) {
                    return send_msg(cfd, "ERR Перезапись");
                }
            } else {
                off_t end = lseek(db->fd, 0, SEEK_END);
                char line[LINE_SIZE];
                int n = snprintf(line, sizeof(line), "%s\n", norm);
                if (end < 0 || n < 0 ||
                    write_all(db->fd, line, (size_t)n) != 0 ||
                    set_rec(db, pos, end, 1) != 0 ||
                    sync_file(db) != 0) {
                    return send_msg(cfd, "ERR Перенос");
                }
            }
        }

        snprintf(ok, sizeof(ok), "OK INSERTED key=%ld", pos);
        return send_msg(cfd, ok);
    }

    if (strncmp(cmd, "DELETE FROM ", 12) == 0) {
        char *p = cmd + 12;
        char *nk = strstr(p, "NUMBER");
        char target[NAME_SIZE];
        if (take_dbname(p, nk, target, sizeof(target)) != 0) return send_msg(cfd, "ERR Синтаксис DELETE");
        if (strcmp(target, db->name) != 0) return send_msg(cfd, "ERR Неверная БД");

        long key;
        if (integer_or_not(nk + 6, &key) != 0) return send_msg(cfd, "ERR NUMBER");

        StruIndex *r = find_rec(db, key);
        char old[LINE_SIZE];
        if (!r || !r->active || read_line_at(db->fd, r->off, old, sizeof(old)) != 0) {
            return send_msg(cfd, "ERR Запись");
        }

        size_t olen = strlen(old);
        char blank[LINE_SIZE];
        memset(blank, ' ', olen);
        blank[olen] = '\n';

        if (lseek(db->fd, r->off, SEEK_SET) < 0 ||
            write_all(db->fd, blank, olen + 1) != 0 ||
            set_rec(db, key, r->off, 0) != 0 ||
            sync_file(db) != 0) {
            return send_msg(cfd, "ERR Удаление");
        }

        snprintf(ok, sizeof(ok), "OK DELETED key=%ld", key);
        return send_msg(cfd, ok);
    }

    return send_msg(cfd, "ERR Неизвестная команда");
}

int main(void) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) return 1;

    int opt = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_ANY),
        .sin_port = htons(PORT),
    };

    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(lfd, 16) < 0) {
        close(lfd);
        return 1;
    }

    printf("Server listening on %d\n", PORT);
    DB db = {.fd = -1};

    for (;;) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            continue;
        }

        char buf[BUF_SIZE];
        size_t used = 0;

        while (1) {
            ssize_t n = recv(cfd, buf + used, sizeof(buf) - 1 - used, 0);
            if (n <= 0) break;

            used += (size_t)n;
            buf[used] = '\0';

            char *p = buf;
            char *nl;
            while ((nl = strchr(p, '\n')) != NULL) {
                *nl = '\0';
                handle_cmd(&db, cfd, p);
                p = nl + 1;
            }

            size_t rem = (size_t)((buf + used) - p);
            if (rem > 0) memmove(buf, p, rem);
            used = rem;
        }

        close(cfd);
    }
}