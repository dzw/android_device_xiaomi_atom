/*
 * touchfix - FocalTech 触摸驱动辅助工具
 *
 * 背景：atom 使用的是预编译内核，其 fts_ts 驱动在 suspend/resume 周期后
 * 没有让触摸 IC 退出手势（gesture）模式，导致亮屏后触摸上报的全是
 * KEY_WAKEUP（双击手势），没有任何 ABS_MT 坐标，表现为"亮屏后无法触控"。
 * 重新 probe 一次 i2c 驱动可以让 IC 回到正常报点模式。
 *
 * 用法：
 *   touchfix reinit            重新绑定 i2c 驱动（unbind + bind）
 *   touchfix ioctl <mode> <val> [get]
 *                              对 /dev/xiaomi-touch 发 SET/GET_CUR_VALUE
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define UNBIND_PATH "/sys/bus/i2c/drivers/fts_ts/unbind"
#define BIND_PATH "/sys/bus/i2c/drivers/fts_ts/bind"
#define I2C_DEV_NAME "0-0038"
#define XIAOMI_TOUCH_DEV "/dev/xiaomi-touch"

/* /dev/xiaomi-touch 的 ioctl 命令只取 _IOC_NR(cmd) */
#define CMD_SET_CUR_VALUE 0
#define CMD_GET_CUR_VALUE 1
#define BUF_INTS 256

static int write_str(const char *path, const char *value)
{
	int fd = open(path, O_WRONLY);
	int ret;

	if (fd < 0)
		return -errno;

	ret = write(fd, value, strlen(value));
	if (ret < 0)
		ret = -errno;
	else
		ret = 0;

	close(fd);
	return ret;
}

static int do_reinit(void)
{
	int ret;

	/* 等驱动的 resume 路径走完，避免和它抢 i2c 总线 */
	usleep(500000);

	ret = write_str(UNBIND_PATH, I2C_DEV_NAME);
	if (ret) {
		printf("unbind failed: %s\n", strerror(-ret));
		return 1;
	}

	usleep(200000);

	ret = write_str(BIND_PATH, I2C_DEV_NAME);
	if (ret) {
		printf("bind failed: %s\n", strerror(-ret));
		return 1;
	}

	printf("touch driver reinit done\n");
	return 0;
}

static int do_ioctl(int mode, int value, int is_get)
{
	static int buf[BUF_INTS];
	int fd, ret;

	fd = open(XIAOMI_TOUCH_DEV, O_RDWR);
	if (fd < 0) {
		printf("open %s failed: %s\n", XIAOMI_TOUCH_DEV, strerror(errno));
		return 1;
	}

	memset(buf, 0, sizeof(buf));
	buf[0] = 0;	/* touch id */
	buf[1] = mode;
	buf[2] = value;

	ret = ioctl(fd, is_get ? CMD_GET_CUR_VALUE : CMD_SET_CUR_VALUE, buf);
	printf("ioctl %s mode=%d value=%d ret=%d errno=%d -> [%d, %d, %d]\n",
	       is_get ? "get" : "set", mode, value, ret, errno,
	       buf[0], buf[1], buf[2]);
	close(fd);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2 || !strcmp(argv[1], "reinit"))
		return do_reinit();

	if (!strcmp(argv[1], "ioctl") && argc >= 4)
		return do_ioctl(atoi(argv[2]), atoi(argv[3]), argc > 4);

	printf("usage: %s reinit | ioctl <mode> <value> [get]\n", argv[0]);
	return 1;
}
