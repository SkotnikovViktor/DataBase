#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#include <sys/socket.h> 
#include <netinet/in.h> 
#include <arpa/inet.h>  
#include <signal.h>  
#include <stdlib.h>   

#define SIZE_ZAPISI 256 // Размер одного блока
#define LEN_FILE_NAME 257 // Максимальный размер имени файла
#define PORT 6767


int check_name(char *name){ // Функция проверка имени
    

    if (name == NULL || strlen(name) >= LEN_FILE_NAME || strlen(name) == 0){
        return 0;
    }


    size_t len = strlen(name);
    
    char *start = name;
    while (isspace((unsigned char)*start)){
        start++;
    } if (*start == '\0'){
        return 0;
    }

    char *end = name + len - 1;
    while (end > name && isspace((unsigned char)*end)){
        end--;
    }


    size_t new_len = end - start + 1;
    memmove(name, start, new_len);
    name[new_len] = '\0';



    for(int i = 0; i < strlen(name); i++){
        char symbol = name[i];

        if (!isalnum((unsigned char)symbol) && symbol != '_'){
            return 0;
        }
    }

    return 1;
}




int open_file(const char *name, int create){
    char buffer[LEN_FILE_NAME + 32];
    snprintf(buffer, sizeof(buffer), "%s.txt", name);

    int flag = O_RDWR;
    if (create){
        flag |= (O_CREAT | O_EXCL);
    }

    int ds = open(buffer, flag, 0644);

    if (ds < 0){
        return -1;
    }

    return ds;
}


long long count_text_in_base(int ds){ // Сколько записей в базе, передаём файловый дисриптор
    struct stat st;
    int result = fstat(ds, &st); // получаем информацию о файле
    
    if (result < 0 || st.st_size % SIZE_ZAPISI != 0){
        return -1;
    }

    else{
        long long size = (st.st_size / SIZE_ZAPISI);
        return size;
    }
}



int read_on_nomer(int ds, int nomer, char *buf, size_t bufsize){
    int count = count_text_in_base(ds);
    if (nomer < 1 || count < 0){ //  Такого номера нет
        return -1;
    }

    if (nomer > count){ // Вышли за границу
        return 0; 
    }


    off_t off = (off_t)(nomer - 1) * SIZE_ZAPISI; // С какого байта читать
    off_t move_ls = lseek(ds, off, SEEK_SET);

    if (move_ls < 0){ // Не удалось сместить курсор в файле
        return -1;
    }

    char buffer[SIZE_ZAPISI];
    size_t got = 0;
    while (got < SIZE_ZAPISI){
        int read_info = read(ds, buffer + got, SIZE_ZAPISI - got);
        if (read_info < 0){
            if (errno == EINTR){ // Игнорируем ошибку прерывания
                continue;
            }
            else{
                return -1;
            }
        }

        if (read_info == 0){ // Конец файла ПОДУМАТЬ!!!
            return -1;
        }
        got += (size_t)read_info;
    }


        size_t n = SIZE_ZAPISI - 1;
        while (n > 0 && buffer[n - 1] == ' '){
            n--;
        }

        if (n >= bufsize){
            return -1; // Если текст длиной n не влизает в буфер, который нам дали
        }

        memcpy(buf, buffer, n); // Скопировали n байт
        buf[n] = '\0'; // В конец добавили конец строки
        


    return 1;
}




int write_on_nomer(int ds, int nomer, const char *text){

    if (nomer < 1){
        return -1; // Выходим так как номер должен быть >=1
    }

    if (text == NULL || strlen(text) >= SIZE_ZAPISI){
        return -1;
    }


    int count = count_text_in_base(ds);
    if (count < 0){
        return -1; 
    }

    
    char buffer[SIZE_ZAPISI];
    memset(buffer, ' ', SIZE_ZAPISI);
    strcpy(buffer, text);
    buffer[SIZE_ZAPISI - 1] = '\n';


    if (nomer > count){
        char empty_buffer[SIZE_ZAPISI];
        memset(empty_buffer, ' ', SIZE_ZAPISI);
        empty_buffer[SIZE_ZAPISI - 1] = '\n';

        for (int i = count + 1; i < nomer; i++){
            off_t off = (off_t)(i - 1) * SIZE_ZAPISI;

            if (lseek(ds, off, SEEK_SET) < 0){
                return -1;
            }

            ssize_t w = write(ds, empty_buffer, SIZE_ZAPISI);

            if (w != SIZE_ZAPISI){
                return -1;
            }
        }
    }

    off_t off = (off_t)(nomer - 1) * SIZE_ZAPISI;
    if (lseek(ds, off, SEEK_SET) < 0){
        return -1;
    }

    ssize_t w = write(ds, buffer, SIZE_ZAPISI);
    if (w != SIZE_ZAPISI){ // если записалось не всё
        return -1;
    }

    return 1; 
}
   


int delete_on_nomer(int ds, int nomer){
    if (nomer <= 0){
        return -1;
    }


    int result = count_text_in_base(ds);
    if (result < 0){
        return -1; // удалять нечего
    }
    if (nomer > result){
        return 0; // записей меньше чем номер удаляемого 
    }

    char empty_buffer[SIZE_ZAPISI];
    memset(empty_buffer, ' ', SIZE_ZAPISI);
    empty_buffer[SIZE_ZAPISI - 1] = '\n';

    off_t off = (off_t)(nomer - 1) * SIZE_ZAPISI;

    if (lseek(ds, off, SEEK_SET) < 0){
        return -1; // сместились не успешно
    }

    int w = write(ds, empty_buffer, SIZE_ZAPISI);
    if (w != SIZE_ZAPISI){
        return -1; // записали не всё
    }

    return 1;

}


void send_back(int client_ds, const char *message){
    write(client_ds, message, strlen(message));
    write(client_ds, "\nEND\n", 5);
}



int check_command(int client_ds, char *cmd, int *db_ds, char *db_name){
    size_t len = strlen(cmd);
    
    if (len > 0 && cmd[len - 1] == ';'){
        cmd[len - 1] = '\0';
    }

    printf("Сервер получил: [%s]\n", cmd);

    if (strncmp(cmd, "CREATE DB ", 10) == 0){
        char *name = cmd + 10;

        if (check_name(name) == 0){ // проверка имени
            send_back(client_ds, "Ошибка - в имени файла имеется недопустимый символ");
            return 1;
        }


        *db_ds = open_file(name, 1);

        if (*db_ds >= 0){
            strcpy(db_name, name);
            send_back(client_ds, "Успешно! База создана и открыта");
        }

        else{
            send_back(client_ds, "Ошибка - не удалось создать базу");
        }
    }

    else if (strncmp(cmd, "OPEN DB ", 8) == 0){
        char *name = cmd + 8;

        if (check_name(name) == 0){
            send_back(client_ds, "Ошибка - в имени файла имеется недопустимый символ");
            return 1;
        }

        *db_ds = open_file(name, 0);

        if (*db_ds >= 0){
            strcpy(db_name, name);
            send_back(client_ds ,"Успешно! База открыта");
        }
        else{
            send_back(client_ds, "Ошибка - не удалось открыть базу");
        }
    }

    else if (strncmp(cmd, "SELECT ", 7) == 0){
        if (*db_ds < 0){
            send_back(client_ds, "Ошибка - база не открыта");
            return 1;
        }

        char *arg = cmd + 7; // после select

        if (strcmp(arg, "*") == 0){
            int count = count_text_in_base(*db_ds);
            
            if (count <= 0){
                send_back(client_ds, "Предупреждение - база пуста");
                return 1;
            }

        
        char out_buffer[SIZE_ZAPISI * count];
        memset(out_buffer, 0, sizeof(out_buffer));
        for (int i = 1; i <= count; i++){
            char text_buffer[SIZE_ZAPISI];
            if (read_on_nomer(*db_ds, i, text_buffer, sizeof(text_buffer)) == 1){
                if (strlen(text_buffer) > 0){
                    char line[LEN_FILE_NAME + 32];
                    snprintf(line, sizeof(line), "%d: %s\n", i, text_buffer);
                    strncat(out_buffer, line, sizeof(out_buffer) - strlen(out_buffer) - 1);
                }
            }
        }
        if (strlen(out_buffer) == 0){

            send_back(client_ds, "База пуста");
        }
        else{
            strncat(out_buffer, "Запрос успешно выполнен", sizeof(out_buffer) - strlen(out_buffer) - 1);
            send_back(client_ds, out_buffer);
        }

        }

        else{
            int nomer = atoi(arg); // преобразуем строку в число
            char text_buffer[SIZE_ZAPISI];

            if (read_on_nomer(*db_ds, nomer, text_buffer, sizeof(text_buffer)) == 1){
                if (strlen(text_buffer) == 0){
                    send_back(client_ds, "Запись пуста");
                }
                else{
                    send_back(client_ds, text_buffer);
                }
            }
            
            else{
                send_back(client_ds, "Ошибка - записи с таким номером не существует");
            }
        }
    }


    else if (strncmp(cmd, "INSERTBACK INTO ", 16) == 0){
        if (*db_ds < 0){
            send_back(client_ds, "Ошибка - база не открыта");
            return 1;
        }
        

        char *start = strstr(cmd, "VALUES ("); // ищем подстроку
        char *end = strchr(cmd, ')');

        if (start && end && end > start){
            start += 8; // пропускаем VALUES (
            *end = '\0';
        

            int count = count_text_in_base(*db_ds);
            if (write_on_nomer(*db_ds, count + 1, start) == 1){
                send_back(client_ds, "Успешно добавлено в конец");
            }
            else{
                send_back(client_ds, "Ошибка записи");
            }
        }

        else{
            send_back(client_ds, "Ошибка синтакиссиа INSERTBACK");
        }

    }



    else if (strncmp(cmd, "INSERT INTO ", 12) == 0){
        if (*db_ds < 0){
            send_back(client_ds, "Ошибка - база не открыта");
            return 1;
        }

        char *start = strstr(cmd, "VALUES (");
        char *end = strchr(cmd, ')');
        char *on_pos = strstr(cmd, "ON ");

        if (start && end && on_pos && start < end && on_pos > end){
            start += 8;
            *end = '\0';

            int nomer = atoi(on_pos+3); // число после


            if (write_on_nomer(*db_ds, nomer, start) == 1){
                send_back(client_ds, "Успешно вставлено");
            }

            else {
                send_back(client_ds, "Ошибка записи");
            }

        } 
        
        else {
            send_back(client_ds, "Ошибка синтаксиса INSERT");
        }
    }

    else if (strncmp(cmd, "DELETE FROM ", 12) == 0){
        if (*db_ds < 0){
            send_back(client_ds, "Ошибка - база не открыта");
            return 1;
        }

        char *num_pos = strstr(cmd, "NUMBER ");
        if (num_pos) {
            int nomer = atoi(num_pos + 7);

            if (delete_on_nomer(*db_ds, nomer) == 1){
                send_back(client_ds, "Успешно удалено");
            }
            else{
                send_back(client_ds, "Ошибка - ошибка удаления");
            }
        }

        else{
            send_back(client_ds, "Ошибка - ошибка синтаксиса delete");
        }
    
    }

    else if (strncmp(cmd, "CLOSE DB", 8) == 0){


        if (*db_ds < 0){
            send_back(client_ds, "Ошибка - база не открыта");
            return 1;
        }

        int cl = close(*db_ds);
        
        if (cl == 0){
            *db_ds = -1; // сбрасываем для программы
            send_back(client_ds, "Успешно - база данных закрыта");
            return 1;
        }

        else{
            send_back(client_ds, "Ошибка - база данных не было закрыта");
            return 1;
        }

        
    }

    else{
        send_back(client_ds, "Ошибка - команда не найдена");
        return 1;
    }

    return 1;
    
}





int main(void){
    signal(SIGPIPE, SIG_IGN); // если клиент отключиться резко

    int server_ds = socket(AF_INET, SOCK_STREAM, 0);
    if (server_ds < 0){
        perror("Ошибка сокета");
        return 1;
    }


    int opt = 1;
    setsockopt(server_ds, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(PORT);

    if (bind(server_ds, (struct sockaddr*)&addr, sizeof(addr)) < 0){
        perror("Ошибка привязки сокета к адресу и порту");
        return 1;
    }


    if (listen(server_ds, 10) < 0){
        perror("Ошибка прослушивания");
        return 1;
    }


    printf("Сервер работает по порту %d\n", PORT);

    while (1){
        
        int client_ds = accept(server_ds, NULL, NULL);
        if (client_ds < 0){
            continue;
        }

        int db_ds = -1; // дескриптор открытой бд
        char db_name[LEN_FILE_NAME] = {0};
        char buffer[1024]; // буфер для команд

        while (1){ // читаем команды клиента
            int bytes_read = 0;
            char symbol;

            while (read(client_ds, &symbol, 1) == 1){
                if (symbol == '\r'){
                    continue;
                }
                if (symbol == '\n'){
                    break;
                }
                
                buffer[bytes_read++] = symbol;

                if (bytes_read >= 1023){
                    break;
                }
            }


            if (bytes_read == 0){
                break;
            }

            buffer[bytes_read] = '\0';
            check_command(client_ds, buffer, &db_ds, db_name); // обработки входных комманд
           

            
        }

        if (db_ds >= 0){
            close(db_ds);
        }
    }

    return 0;

}