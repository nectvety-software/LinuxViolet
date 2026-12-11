/* cam_topology - dump the camera media-controller topology.
 *
 * First step of the NovaLinux native camera userspace: enumerate entities,
 * pads and links of /dev/media0 so the pipeline (sensor -> csiphy -> isp ->
 * vfe) can be configured without the Android HAL.
 *
 *   cam_topology [/dev/media0]
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/media.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>

static const char *etype(unsigned int t)
{
	t &= 0xffff;
	switch (t) {
	case MEDIA_ENT_T_DEVNODE_V4L: return "v4l";
	case MEDIA_ENT_T_DEVNODE_FB: return "fb";
	case MEDIA_ENT_T_DEVNODE_ALSA: return "alsa";
	case MEDIA_ENT_T_DEVNODE_DVB: return "dvb";
	case MEDIA_ENT_T_V4L2_SUBDEV_SENSOR: return "sensor";
	case MEDIA_ENT_T_V4L2_SUBDEV_FLASH: return "flash";
	case MEDIA_ENT_T_V4L2_SUBDEV_LENS: return "lens";
	case MEDIA_ENT_T_V4L2_SUBDEV_DECODER: return "decoder";
	case MEDIA_ENT_T_V4L2_SUBDEV_TUNER: return "tuner";
	default:
		switch (t & 0xff000000) {
		case MEDIA_ENT_T_V4L2_SUBDEV: return "subdev";
		case MEDIA_ENT_T_V4L2_VIDEO: return "video";
		}
		return "other";
	}
}

int main(int argc, char **argv)
{
	const char *dev = argc > 1 ? argv[1] : "/dev/media0";
	int fd = open(dev, O_RDWR);
	if (fd < 0) {
		perror(dev);
		return 1;
	}
	struct media_device_info info;
	memset(&info, 0, sizeof(info));
	if (ioctl(fd, MEDIA_IOC_DEVICE_INFO, &info) == 0)
		printf("== %s: driver=%s model=%s bus=%s\n", dev, info.driver,
		       info.model, info.bus_info);

	int nent = 0;
	unsigned ids[256];
	char names[256][32];
	unsigned next = 0 | MEDIA_ENT_ID_FLAG_NEXT;
	while (nent < 256) {
		struct media_entity_desc e;
		memset(&e, 0, sizeof(e));
		e.id = next;
		if (ioctl(fd, MEDIA_IOC_ENUM_ENTITIES, &e) < 0)
			break;
		ids[nent] = e.id;
		snprintf(names[nent], sizeof(names[0]), "%s", e.name);
		printf("%3d  id=%u  %-28s %-7s  pads=%u links=%u\n", nent, e.id,
		       e.name, etype(e.type), e.pads, e.links);
		nent++;
		next = e.id | MEDIA_ENT_ID_FLAG_NEXT;
	}

	printf("== links ==\n");
	for (int i = 0; i < nent; i++) {
		struct media_entity_desc e;
		memset(&e, 0, sizeof(e));
		e.id = ids[i];
		if (ioctl(fd, MEDIA_IOC_ENUM_ENTITIES, &e) < 0)
			continue;
		if (!e.links)
			continue;
		struct media_links_enum le;
		struct media_pad_desc pads[32];
		struct media_link_desc links[32];
		memset(&le, 0, sizeof(le));
		le.entity = e.id;
		le.pads = pads;
		le.links = links;
		if (ioctl(fd, MEDIA_IOC_ENUM_LINKS, &le) < 0)
			continue;
		unsigned nl = e.links < 32 ? e.links : 32;
		for (unsigned k = 0; k < nl; k++) {
			printf("  %s:%u -> ent %u:%u%s\n", e.name,
			       links[k].source.index, links[k].sink.entity,
			       links[k].sink.index,
			       (links[k].flags & MEDIA_LNK_FL_ENABLED) ? "" : " (off)");
		}
	}
	close(fd);
	return 0;
}
