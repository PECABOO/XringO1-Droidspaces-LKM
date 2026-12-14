#define _GNU_SOURCE
#include <errno.h>
#include <linux/ipc.h>
#include <linux/mqueue.h>
#include <linux/sem.h>
#include <fcntl.h>
#include <linux/sched.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static int wait_ok(pid_t pid)
{
	int status;
	if (waitpid(pid, &status, 0) != pid) { perror("waitpid"); return 1; }
	if (!WIFEXITED(status) || WEXITSTATUS(status)) {
		printf("child %d status=0x%x\n", pid, status); return 1;
	}
	return 0;
}

static void show_status(void)
{
	char line[256];
	FILE *f = fopen("/proc/self/status", "r");
	if (!f) return;
	while (fgets(line, sizeof(line), f))
		if (!strncmp(line, "NSpid:", 6) || !strncmp(line, "NStgid:", 8))
			printf("%s", line);
	fclose(f);
}

static int pid_worker(void)
{
	pid_t before = getpid();
	if (unshare(CLONE_NEWPID)) { perror("unshare NEWPID"); return 1; }
	printf("unshare NEWPID: caller pid=%d unchanged=%d\n", getpid(), getpid() == before);
	if (getpid() != before) return 1;
	pid_t init = fork();
	if (init < 0) { perror("fork init"); return 1; }
	if (!init) {
		printf("namespace init: pid=%d ppid=%d\n", getpid(), getppid());
		show_status();
		if (getpid() != 1 || getppid() != 0) _exit(2);
		pid_t ordinary = fork();
		if (ordinary < 0) _exit(3);
		if (!ordinary) {
			printf("namespace child: pid=%d ppid=%d\n", getpid(), getppid());
			_exit(getpid() <= 1 || getppid() != 1);
		}
		if (wait_ok(ordinary)) _exit(4);
		if (unshare(CLONE_NEWPID)) { perror("nested unshare"); _exit(5); }
		pid_t nested = fork();
		if (nested < 0) _exit(6);
		if (!nested) {
			printf("nested init: pid=%d ppid=%d\n", getpid(), getppid());
			show_status();
			_exit(getpid() != 1 || getppid() != 0);
		}
		_exit(wait_ok(nested));
	}
	int ret = wait_ok(init);
	printf("PID creation/nesting/exit: %s\n", ret ? "FAIL" : "PASS");
	return ret;
}

struct resources { int msg, sem, shm; };
static void cleanup(struct resources r)
{
	if (r.msg >= 0) syscall(SYS_msgctl, r.msg, IPC_RMID, 0);
	if (r.sem >= 0) syscall(SYS_semctl, r.sem, 0, IPC_RMID, 0);
	if (r.shm >= 0) syscall(SYS_shmctl, r.shm, IPC_RMID, 0);
}
static struct resources create(int key)
{
	struct resources r = {
		.msg = syscall(SYS_msgget, key, IPC_CREAT | IPC_EXCL | 0600),
		.sem = syscall(SYS_semget, key, 1, IPC_CREAT | IPC_EXCL | 0600),
		.shm = syscall(SYS_shmget, key, 4096, IPC_CREAT | IPC_EXCL | 0600),
	};
	printf("create key=0x%x: msg=%d sem=%d shm=%d\n", key, r.msg, r.sem, r.shm);
	return r;
}
static int valid(struct resources r) { return r.msg >= 0 && r.sem >= 0 && r.shm >= 0; }

static int ipc_worker(void)
{
	int key = 0x44530000 | (getpid() & 0xffff), fail = 0;
	struct resources host = create(key);
	if (!valid(host)) { perror("host IPC create"); cleanup(host); return 1; }
	struct { long type; char text[16]; } msg = { 1, "host payload" }, received = {0};
	char *memory = (char *)syscall(SYS_shmat, host.shm, 0, 0);
	if (memory == (void *)-1) { perror("shmat"); cleanup(host); return 2; }
	strcpy(memory, "host memory");
	if (syscall(SYS_msgsnd, host.msg, &msg, sizeof(msg.text), IPC_NOWAIT) ||
	    syscall(SYS_semctl, host.sem, 0, SETVAL, 7)) {
		perror("IPC initialize"); fail = 1; goto done;
	}
	pid_t child = fork();
	if (child < 0) { fail = 1; goto done; }
	if (!child) {
		if (unshare(CLONE_NEWIPC)) { perror("unshare NEWIPC"); _exit(3); }
		long m = syscall(SYS_msgget, key, 0); int me = errno;
		long s = syscall(SYS_semget, key, 1, 0); int se = errno;
		long h = syscall(SYS_shmget, key, 4096, 0); int he = errno;
		printf("new IPC namespace host-key lookups: msg=%ld/%d sem=%ld/%d shm=%ld/%d\n",m,me,s,se,h,he);
		if (m != -1 || me != ENOENT || s != -1 || se != ENOENT || h != -1 || he != ENOENT) _exit(4);
		struct resources own = create(key);
		int rc = !valid(own);
		if (!rc) {
			char *p = (char *)syscall(SYS_shmat, own.shm, 0, 0);
			if (p == (void *)-1) rc = 1;
			else { strcpy(p, "child memory"); syscall(SYS_shmdt, p); }
			rc |= syscall(SYS_semctl, own.sem, 0, SETVAL, 9) != 0;
		}
		cleanup(own);
		_exit(rc);
	}
	fail |= wait_ok(child);
	long n = syscall(SYS_msgrcv, host.msg, &received, sizeof(received.text), 1, IPC_NOWAIT);
	long value = syscall(SYS_semctl, host.sem, 0, GETVAL, 0);
	printf("host preserved: message=%.*s n=%ld sem=%ld shm=%s\n",16,received.text,n,value,memory);
	fail |= n != sizeof(received.text) || strcmp(received.text, msg.text) || value != 7 || strcmp(memory,"host memory");
	if (!fail) {
		pid_t undo = fork();
		if (!undo) {
			struct sembuf op = { .sem_num = 0, .sem_op = -2, .sem_flg = SEM_UNDO };
			_exit(syscall(SYS_semop, host.sem, &op, 1) ? 8 : 0);
		}
		if (undo < 0 || wait_ok(undo)) { fail = 1; goto done; }
		/* The module's exit worker applies undo asynchronously. */
		for (int i = 0; i < 100; i++) {
			value = syscall(SYS_semctl, host.sem, 0, GETVAL, 0);
			if (value == 7) break;
			usleep(10000);
		}
		printf("SEM_UNDO after worker exit: value=%ld expected=7\n", value);
		fail |= value != 7;
	}
done:
	syscall(SYS_shmdt, memory);
	cleanup(host);
	printf("SysV message/semaphore/shared-memory isolation: %s\n", fail ? "FAIL" : "PASS");
	return fail;
}

static int reap_worker(void)
{
	int report[2], go[2], orphan;
	if (pipe(report) || pipe(go)) return 1;
	pid_t manager = fork();
	if (manager < 0) return 1;
	if (!manager) {
		if (unshare(CLONE_NEWPID)) _exit(2);
		pid_t init = fork();
		if (init < 0) _exit(3);
		if (!init) {
			close(go[1]);
			pid_t child = fork();
			if (child < 0) _exit(4);
			if (!child) {
				/* /proc is still the host instance, so self gives the host PID. */
				char buf[64] = {0};
				if (readlink("/proc/self",buf,sizeof(buf)-1) <= 0) _exit(5);
				int host_pid = atoi(buf);
				write(report[1], &host_pid, sizeof(host_pid));
				for (;;) pause();
			}
			char c;
			read(go[0], &c, 1);
			_exit(0);
		}
		_exit(wait_ok(init));
	}
	close(report[1]); close(go[0]);
	if (read(report[0], &orphan, sizeof(orphan)) != sizeof(orphan)) return 1;
	write(go[1], "x", 1); close(go[1]);
	int ret = wait_ok(manager);
	if (orphan <= 0) return 1;
	for (int i = 0; i < 200; i++) {
		if (kill(orphan, 0) < 0 && errno == ESRCH) break;
		usleep(10000);
	}
	errno = 0;
	int gone = kill(orphan, 0) < 0 && errno == ESRCH;
	printf("PID init exit reaps live descendant: host_child=%d gone=%d\n",orphan,gone);
	return ret || !gone;
}

static int mq_worker(void)
{
	char name[64]; snprintf(name,sizeof(name),"ds_jinghu_%d",getpid());
	struct mq_attr attr = { .mq_maxmsg=4, .mq_msgsize=64 };
	int fd = syscall(SYS_mq_open,name,O_CREAT|O_EXCL|O_RDWR|O_NONBLOCK,0600,&attr);
	if (fd < 0) { perror("mq_open"); return 1; }
	char text[] = "mqueue host", received[64] = {0}; unsigned int prio = 0;
	int ret = syscall(SYS_mq_timedsend,fd,text,sizeof(text),3,0) != 0;
	if (ret) perror("mq_timedsend");
	pid_t child = fork();
	if (!child) {
		if (unshare(CLONE_NEWIPC)) _exit(2);
		errno = 0;
		int absent = syscall(SYS_mq_open,name,O_RDWR|O_NONBLOCK,0,0);
		printf("mqueue new-namespace host lookup: fd=%d errno=%d\n",absent,errno);
		if (absent >= 0 || errno != ENOENT) _exit(3);
		int own = syscall(SYS_mq_open,name,O_CREAT|O_EXCL|O_RDWR|O_NONBLOCK,0600,&attr);
		if (own < 0) { perror("child mq_open"); _exit(4); }
		syscall(SYS_mq_unlink,name); close(own); _exit(0);
	}
	ret |= child < 0 || wait_ok(child);
	long n = syscall(SYS_mq_timedreceive,fd,received,sizeof(received),&prio,0);
	printf("mqueue host preserved: size=%ld priority=%u message=%s\n",n,prio,received);
	ret |= n != sizeof(text) || prio != 3 || strcmp(text,received);
	syscall(SYS_mq_unlink,name);close(fd);
	return ret;
}

static int clone_child(void *unused)
{
	(void)unused;
	printf("clone namespace child: pid=%d ppid=%d\n",getpid(),getppid());
	return getpid() != 1 || getppid() != 0;
}
static int clone_worker(void)
{
	void *stack = malloc(1024 * 1024);
	if (!stack) return 1;
	pid_t child = clone(clone_child,(char *)stack+1024*1024,CLONE_NEWPID|CLONE_NEWIPC|SIGCHLD,0);
	if (child < 0) { perror("clone NEWPID|NEWIPC"); free(stack); return 1; }
	int ret = wait_ok(child);
	free(stack);
	struct clone_args args = { .flags=CLONE_NEWPID|CLONE_NEWIPC, .exit_signal=SIGCHLD };
	child = syscall(SYS_clone3,&args,sizeof(args));
	if (child < 0) { perror("clone3 NEWPID|NEWIPC"); return 1; }
	if (!child) {
		/* Raw clone3 bypasses bionic's fork/clone PID cache reset. */
		long actual_pid = syscall(SYS_getpid), actual_ppid = syscall(SYS_getppid);
		printf("clone3 namespace child: kernel_pid=%ld kernel_ppid=%ld\n",actual_pid,actual_ppid);
		_exit(actual_pid!=1 || actual_ppid!=0);
	}
	ret |= wait_ok(child);
	return ret;
}

int main(int argc, char **argv)
{
	setbuf(stdout, NULL);
	prctl(PR_SET_NAME, "ds-ns-test", 0, 0, 0);
	alarm(25);
	/* Keep the ADB caller outside any namespace created by the worker. */
	pid_t worker = fork();
	if (worker < 0) return 1;
	if (!worker) {
		alarm(20);
		int rc = argc > 1 && !strcmp(argv[1], "ipc") ? ipc_worker() :
			argc > 1 && !strcmp(argv[1], "reap") ? reap_worker() :
			argc > 1 && !strcmp(argv[1], "clone") ? clone_worker() :
			argc > 1 && !strcmp(argv[1], "mq") ? mq_worker() : pid_worker();
		_exit(rc);
	}
	return wait_ok(worker);
}
