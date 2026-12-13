#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/workqueue.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/random.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#define WORKS_COUNT 6
#define MAX_ACTIVE  2

enum lab_state { LAB_QUEUED, LAB_RUNNING, LAB_DONE, LAB_CANCELED };

static const char *const state_names[] = {
	"queued", "running", "done", "canceled"
};

struct lab_work {
	struct work_struct work;
	unsigned int id;
	unsigned int stages;
	unsigned int completed;
	int state;
	bool cancel;
};

static struct workqueue_struct *queue;
static struct proc_dir_entry *proc_entry;
static struct lab_work *works[WORKS_COUNT];
static unsigned int created;

static void lab_work_handler(struct work_struct *work)
{
	struct lab_work *item = container_of(work, struct lab_work, work);
	unsigned int stage;

	WRITE_ONCE(item->state, LAB_RUNNING);
	pr_info("tsulab: work %u started, %u stages\n", item->id, item->stages);

	for (stage = 0; stage < item->stages; ++stage) {
		if (READ_ONCE(item->cancel)) {
			pr_info("tsulab: work %u canceled before stage %u\n",
				item->id, stage + 1);
			WRITE_ONCE(item->state, LAB_CANCELED);
			return;
		}
		pr_info("tsulab: work %u: stage %u/%u\n",
			item->id, stage + 1, item->stages);
		msleep(1000);
		WRITE_ONCE(item->completed, stage + 1);
	}

	WRITE_ONCE(item->state, LAB_DONE);
	pr_info("tsulab: work %u finished\n", item->id);
}

static int lab_proc_show(struct seq_file *m, void *v)
{
	unsigned int i;

	seq_printf(m, "queue: tsulab_queue, max_active=%d, works=%u\n",
		   MAX_ACTIVE, created);
	for (i = 0; i < created; ++i) {
		struct lab_work *w = works[i];

		seq_printf(m, "work %u: %-8s stage %u/%u\n", w->id,
			   state_names[READ_ONCE(w->state)],
			   READ_ONCE(w->completed), w->stages);
	}
	return 0;
}

static int lab_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, lab_proc_show, NULL);
}

static const struct proc_ops lab_proc_ops = {
	.proc_open    = lab_proc_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static void lab_shutdown(void)
{
	unsigned int i, done = 0, canceled = 0;

	proc_remove(proc_entry);
	proc_entry = NULL;

	for (i = 0; i < created; ++i)
		WRITE_ONCE(works[i]->cancel, true);

	for (i = 0; i < created; ++i)
		if (cancel_work_sync(&works[i]->work))
			works[i]->state = LAB_CANCELED;

	if (queue) {
		flush_workqueue(queue);
		destroy_workqueue(queue);
		queue = NULL;
	}

	for (i = 0; i < created; ++i) {
		struct lab_work *w = works[i];

		pr_info("tsulab: work %u: %s (%u/%u stages)\n",
			w->id, state_names[w->state], w->completed, w->stages);
		if (w->state == LAB_DONE)
			done++;
		else
			canceled++;
		kfree(w);
		works[i] = NULL;
	}
	created = 0;
	pr_info("tsulab: all works accounted for: %u done, %u canceled\n",
		done, canceled);
}

static int __init tsulab_init(void)
{
	unsigned int i;

	queue = alloc_workqueue("tsulab_queue", WQ_UNBOUND, MAX_ACTIVE);
	if (!queue)
		return -ENOMEM;

	for (i = 0; i < WORKS_COUNT; ++i) {
		struct lab_work *w = kzalloc(sizeof(*w), GFP_KERNEL);

		if (!w) {
			lab_shutdown();
			return -ENOMEM;
		}
		w->id = i + 1;
		w->stages = 3 + get_random_u32_below(4);
		w->state = LAB_QUEUED;
		INIT_WORK(&w->work, lab_work_handler);
		works[created++] = w;

		queue_work(queue, &w->work);
		pr_info("tsulab: work %u queued (%u stages)\n", w->id, w->stages);
	}

	proc_entry = proc_create("tsulab", 0444, NULL, &lab_proc_ops);
	if (!proc_entry) {
		lab_shutdown();
		return -ENOMEM;
	}

	pr_info("tsulab: loaded, queue max_active=%d\n", MAX_ACTIVE);
	return 0;
}

static void __exit tsulab_exit(void)
{
	pr_info("tsulab: unloading\n");
	lab_shutdown();
	pr_info("tsulab: unloaded\n");
}

module_init(tsulab_init);
module_exit(tsulab_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Long works in workqueue");